#pragma once

// NOVA Coastal water — couples the spectral ocean, the shallow-water grid and floating bodies.
//
//  - CoastalWater: one WaterSurfaceQuery for physics and one sampling rule for rendering:
//        surface(x, z) = sea_level + ocean_elevation(x, z) * shoaling(depth) + swe_disturbance(x, z)
//    shoaling(depth) = Ks * taper, with Ks = sqrt(cg_deep / cg(depth)) (linear theory energy flux
//    conservation, evaluated at the ocean's peak wavenumber) and the wave height capped by the
//    McCowan breaking limit H <= 0.78 * depth; taper -> 0 as depth -> 0 so the FFT ocean fades out
//    on the beach where the shallow-water grid takes over.
//    swe_disturbance = (h + b + p) - sea_level inside the grid, 0 outside (blended over
//    blend_cells at the grid border).
//  - ShallowWaterBodyCoupler: two-way coupling for rigid bodies. Every step, per body, for each
//    grid cell under its footprint a vertical ray against the closed hull gives the bottom and
//    top heights; the submerged thickness below a reference surface becomes the cell's pressure
//    head p (so the body pushes water away and makes waves). The reference is a plane (mean +
//    x/z slope) fitted to the previous pressure surface of the ring of cells just OUTSIDE the
//    footprint: referencing each cell to its own previous value makes p integrate its own error
//    and a free body self-excites (measured 0.52 m/s heave std); the outside ring is free of the
//    body's own p, flat at rest (exact Archimedes) and still carries incoming waves. The body's
//    BuoyancySolver sees the pressure surface (so it floats exactly as in still water and rides
//    the waves it and others make). Moving bodies also inject foam where they cut the surface.

#include "nova/physics/buoyancy.hpp"
#include "nova/physics/ocean.hpp"
#include "nova/physics/shallow_water.hpp"

#include <vector>

namespace nova::physics {

struct CoastalWaterParams {
    f32 sea_level = 0.0f;
    u32 blend_cells = 8;          // SWE -> outside blend width at the grid border
    f32 min_depth_taper = 0.05f;  // m, ocean contribution reaches 0 at this depth
};

class CoastalWater {
public:
    CoastalWater(const OceanSimulation* ocean, const ShallowWaterSim* swe, BathymetryFn bathymetry,
                 CoastalWaterParams params = CoastalWaterParams{});

    // Multiplier applied to the ocean elevation at a given still-water depth (0 on dry land).
    [[nodiscard]] f32 shoaling(f32 depth_m) const noexcept;

    [[nodiscard]] WaterSurfaceSample sample(f32 x, f32 z) const;
    [[nodiscard]] WaterSurfaceQuery query() const;
    [[nodiscard]] f32 foam_at(f32 x, f32 z) const noexcept; // max(ocean foam * shoaling, swe foam)

private:
    const OceanSimulation* ocean_;
    const ShallowWaterSim* swe_;
    BathymetryFn bathymetry_;
    CoastalWaterParams params_;
    f32 peak_k_ = 0.0f;
    f32 deep_group_speed_ = 0.0f;
    f32 significant_height_ = 0.0f;
};

// Hull-vs-vertical-ray helpers (closed, outward hull in body space).
struct HullVerticalExtent {
    bool hit = false;
    f32 bottom = 0.0f; // world y
    f32 top = 0.0f;
};
[[nodiscard]] HullVerticalExtent hull_vertical_extent(const BuoyancyHull& hull, const math::Vec3& position,
                                                      const math::Quat& rotation, f32 x, f32 z) noexcept;

class ShallowWaterBodyCoupler {
public:
    struct Body {
        u64 id = 0;
        BuoyancyHull hull;
        BuoyancyBodyState state;   // updated by the host before each step
        BuoyancyResult last;       // filled by step()
    };

    ShallowWaterBodyCoupler(ShallowWaterSim& swe, BuoyancyParams params = BuoyancyParams{});

    Body& add_body(u64 id, BuoyancyHull hull);
    void remove_body(u64 id);
    [[nodiscard]] Body* body(u64 id) noexcept;
    [[nodiscard]] std::span<Body> bodies() noexcept { return bodies_; }

    // 1) rebuild the pressure field from all bodies, 2) advance the SWE by dt,
    // 3) compute forces on every body from the pressure surface (Body::last).
    void step(f32 dt);

    // Volume displaced by all bodies according to the pressure field (sum p * dx^2), m^3.
    [[nodiscard]] f64 displaced_volume() const noexcept;

private:
    ShallowWaterSim* swe_;
    BuoyancySolver solver_;
    std::vector<Body> bodies_;
};

} // namespace nova::physics
