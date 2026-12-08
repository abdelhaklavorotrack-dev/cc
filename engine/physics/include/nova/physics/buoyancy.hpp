#pragma once

// NOVA Buoyancy — hydrostatic + hydrodynamic forces on rigid bodies from any water surface.
//
// Method (Kerner, "Water interaction model for boats in video games", 2015, extended):
//   1. Transform the body's closed hull triangles to world space; sample water height at each
//      vertex through WaterSurfaceQuery.
//   2. Clip every triangle against the water surface (linear interpolation of signed depth along
//      edges) into its submerged part.
//   3. Hydrostatic pressure p = rho * g * depth acting on each submerged triangle along -n.
//      For a flat surface the sum over the closed hull is EXACT Archimedes (divergence theorem):
//      force = rho * g * V_submerged up through the centre of buoyancy, including the correct
//      righting/capsizing torque (metacentric behaviour emerges, it is not scripted).
//   4. Hydrodynamic terms per submerged triangle, using the relative velocity of the triangle
//      centre against the water (vertical surface velocity from the query):
//        - linear + quadratic pressure drag on the normal component (C_pd1, C_pd2),
//        - skin friction along the tangent (viscous, Reynolds-scaled, ITTC 1957 line),
//        - slamming: extra pressure while the wetted area grows quickly (impacts).
//   Results are a force and a torque about the body's centre of mass, ready for
//   AddForce/AddTorque on any rigid-body backend.
//
// Units: SI. Water density default 1025 kg/m^3 (sea water).

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <functional>
#include <span>
#include <vector>

namespace nova::physics {

// Water surface at world (x, z): height and vertical velocity of the surface.
struct WaterSurfaceSample {
    f32 height = 0.0f;
    f32 vertical_velocity = 0.0f;
};
using WaterSurfaceQuery = std::function<WaterSurfaceSample(f32 x, f32 z)>;

struct BuoyancyHull {
    std::vector<math::Vec3> vertices; // body local space (relative to the body origin)
    std::vector<u32> indices;         // closed, outward CCW
};

struct BuoyancyParams {
    f32 water_density = 1025.0f;   // kg/m^3
    f32 gravity = 9.81f;           // m/s^2 (magnitude, acting along -Y)
    f32 pressure_drag_linear = 1500.0f;   // C_pd1, N*s/m per m^2 (tuned: heave settles in ~3 s)
    f32 pressure_drag_quadratic = 500.0f; // C_pd2, N*s^2/m^2 per m^2
    f32 suction_drag_linear = 1500.0f;    // C_sd1 (for faces moving away from the water)
    f32 suction_drag_quadratic = 500.0f;  // C_sd2
    f32 kinematic_viscosity = 1.0e-6f;    // m^2/s (water)
    f32 reference_length = 1.0f;          // m, for the Reynolds number of skin friction
    f32 slamming_coefficient = 1.0f;      // 0 disables slamming
    f32 max_slam_pressure = 2.0e5f;       // Pa clamp
};

struct BuoyancyBodyState {
    math::Vec3 position{0.0f, 0.0f, 0.0f};   // body origin, world
    math::Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    math::Vec3 center_of_mass{0.0f, 0.0f, 0.0f}; // world
    math::Vec3 linear_velocity{0.0f, 0.0f, 0.0f}; // of the COM
    math::Vec3 angular_velocity{0.0f, 0.0f, 0.0f};
};

struct BuoyancyResult {
    math::Vec3 force{0.0f, 0.0f, 0.0f};      // total, world
    math::Vec3 torque{0.0f, 0.0f, 0.0f};     // about center_of_mass, world
    math::Vec3 buoyancy_force{0.0f, 0.0f, 0.0f}; // hydrostatic part only
    f32 submerged_volume = 0.0f;             // m^3 (exact for a flat surface)
    math::Vec3 center_of_buoyancy{0.0f, 0.0f, 0.0f}; // world, valid when submerged_volume > 0
    f32 wetted_area = 0.0f;                  // m^2
    u32 submerged_triangles = 0;             // after clipping
};

class BuoyancySolver {
public:
    explicit BuoyancySolver(BuoyancyParams params = BuoyancyParams{}) noexcept : params_(params) {}
    [[nodiscard]] const BuoyancyParams& params() const noexcept { return params_; }
    void set_params(const BuoyancyParams& p) noexcept { params_ = p; }

    // Stateless except for the previous wetted area per hull slot (slamming); `slot` identifies
    // the body (e.g. its body id). dt is the step the forces will be applied over.
    [[nodiscard]] BuoyancyResult compute(const BuoyancyHull& hull, const BuoyancyBodyState& state,
                                         const WaterSurfaceQuery& water, f32 dt, u64 slot = 0);

    void forget(u64 slot);

private:
    BuoyancyParams params_{};
    std::vector<std::pair<u64, f32>> previous_wetted_; // sorted by slot
    std::vector<math::Vec3> world_scratch_;
    std::vector<f32> depth_scratch_;
    std::vector<f32> surface_velocity_scratch_;
};

// Flat-water convenience query.
[[nodiscard]] WaterSurfaceQuery flat_water(f32 height);

} // namespace nova::physics
