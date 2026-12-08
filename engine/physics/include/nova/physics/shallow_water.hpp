#pragma once

// NOVA Shallow Water — local interactive water: wakes, ripples, reflections, run-up, breaking.
//
// Depth-averaged nonlinear shallow water equations on a cell-centred grid:
//     h_t + (hu)_x + (hv)_z = 0
//     (hu)_t + (hu^2 + g h^2/2)_x + (huv)_z = -g h (b + p)_x - friction + breaking
//     (hv)_t + (huv)_x + (hv^2 + g h^2/2)_z = -g h (b + p)_z - friction + breaking
//   h  water depth, (u, v) velocity, b bathymetry (bed height), p surface pressure head in metres
//   of water (p = pressure / (rho g)) imposed by floating bodies, which is how bodies push water.
//
// Numerics (required properties, each covered by a test):
//   - Finite volume, conservative: total water volume changes only through boundary fluxes.
//   - Well balanced (Audusse et al. 2004 hydrostatic reconstruction on w = h + b + p): a lake at
//     rest over ANY bathymetry and under ANY pressure footprint stays exactly at rest.
//   - Positivity preserving wet/dry fronts (h >= 0 always; cells below dry_threshold are dry).
//   - Second order MUSCL (minmod) in space, SSP-RK2 in time, HLL flux, adaptive CFL substepping.
//   - Bottom friction: Manning, semi-implicit (unconditionally stable).
//   - Wave breaking: Kennedy et al. (2000) eddy-viscosity model. A cell starts breaking when
//     dEta/dt > breaking_onset * sqrt(g h) and stops below breaking_stop * sqrt(g h);
//     nu = 1.44 * h * dEta/dt (B * delta^2 with delta = 1.2) diffuses momentum.
//     breaking() in [0, 1] is the normalised intensity; it also injects foam.
//   - Foam: advected with (u, v) (semi-Lagrangian), exponential decay, injected by breaking and
//     by add_foam() (body contact).
//
// Coordinates: world X/Z; cell (i, k) covers [origin.x + i*dx, +dx) x [origin.y + k*dx, +dx).
// Units: SI.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <functional>
#include <span>
#include <vector>

namespace nova::physics {

enum class ShallowWaterBoundary : u8 {
    Wall,      // reflective
    Absorbing, // sponge layer relaxing towards still water + characteristic outflow
    Inflow,    // wave maker: surface elevation prescribed by ShallowWaterConfig::inflow
};

using BathymetryFn = std::function<f32(f32 x, f32 z)>;          // bed height at world (x, z)
using InflowFn = std::function<f32(f32 x, f32 z, f64 time_s)>;  // target surface elevation (m, absolute)

struct ShallowWaterConfig {
    u32 nx = 256;
    u32 nz = 256;
    f32 cell_size = 0.5f;               // m
    math::Vec2 origin{-64.0f, -64.0f};  // world (x, z) of the grid corner
    f32 gravity = 9.81f;
    f32 sea_level = 0.0f;               // still-water surface used for initialisation / sponges
    f32 cfl = 0.4f;
    u32 max_substeps = 32;
    f32 dry_threshold = 1e-4f;          // m
    f32 manning = 0.02f;                // s/m^(1/3); 0 disables bottom friction
    f32 breaking_onset = 0.65f;
    f32 breaking_stop = 0.15f;
    f32 foam_decay = 0.25f;             // 1/s
    f32 foam_injection = 4.0f;          // 1/s at full breaking
    u32 sponge_cells = 8;
    ShallowWaterBoundary west = ShallowWaterBoundary::Absorbing;  // -X
    ShallowWaterBoundary east = ShallowWaterBoundary::Absorbing;  // +X
    ShallowWaterBoundary south = ShallowWaterBoundary::Absorbing; // -Z
    ShallowWaterBoundary north = ShallowWaterBoundary::Absorbing; // +Z
    InflowFn inflow;                    // used by Inflow boundaries
};

struct ShallowWaterStats {
    u32 substeps = 0;
    f32 max_wave_speed = 0.0f;   // max(|u| + sqrt(g h)), m/s
    f32 breaking_cells = 0.0f;   // fraction of wet cells breaking
    f64 boundary_inflow = 0.0;   // m^3 entered through boundaries since reset (negative = left)
};

class ShallowWaterSim {
public:
    explicit ShallowWaterSim(const ShallowWaterConfig& config = ShallowWaterConfig{});

    [[nodiscard]] const ShallowWaterConfig& config() const noexcept { return config_; }
    void set_inflow(InflowFn fn) { config_.inflow = std::move(fn); }

    // Samples the bed at cell centres (bathymetry follows the grid on recenter()).
    void set_bathymetry(BathymetryFn fn);
    // Lake at rest: h = max(0, sea_level - b - p), velocity 0, foam 0, boundary_inflow 0.
    void reset_to_rest();

    // Floating-body pressure head (m). Call clear_pressure() then add_pressure() every step
    // before step(); the field is kept until cleared.
    void clear_pressure() noexcept;
    void add_pressure(u32 i, u32 k, f32 head_m) noexcept;
    void add_foam(u32 i, u32 k, f32 amount) noexcept;
    void add_volume_momentum(u32 i, u32 k, f32 d_depth, f32 d_hu, f32 d_hv) noexcept;

    void step(f32 dt);

    // Moves the grid by whole cells so that (x, z) is near the centre. Shifted-in cells are
    // initialised at rest from the bathymetry function (volume change is NOT counted as inflow;
    // see recentered_volume()).
    void recenter(f32 x, f32 z);

    // ---- Field access (row-major [k][i]) -------------------------------------------------------
    [[nodiscard]] u32 nx() const noexcept { return config_.nx; }
    [[nodiscard]] u32 nz() const noexcept { return config_.nz; }
    [[nodiscard]] math::Vec2 origin() const noexcept { return config_.origin; }
    [[nodiscard]] std::span<const f32> depth() const noexcept { return h_; }
    [[nodiscard]] std::span<const f32> momentum_x() const noexcept { return hu_; }
    [[nodiscard]] std::span<const f32> momentum_z() const noexcept { return hv_; }
    [[nodiscard]] std::span<const f32> bathymetry() const noexcept { return b_; }
    [[nodiscard]] std::span<const f32> pressure() const noexcept { return p_; }
    [[nodiscard]] std::span<const f32> foam() const noexcept { return foam_; }
    [[nodiscard]] std::span<const f32> breaking() const noexcept { return breaking_; }

    // ---- World queries (bilinear between cell centres, clamped at the grid edge) ---------------
    [[nodiscard]] bool contains(f32 x, f32 z) const noexcept;
    [[nodiscard]] f32 water_depth_at(f32 x, f32 z) const noexcept;
    // Free surface h + b (for dry cells: the bed).
    [[nodiscard]] f32 surface_at(f32 x, f32 z) const noexcept;
    // Pressure surface h + b + p: what a floating body "feels" (flat at rest even under bodies).
    [[nodiscard]] f32 pressure_surface_at(f32 x, f32 z) const noexcept;
    [[nodiscard]] math::Vec2 velocity_at(f32 x, f32 z) const noexcept;
    [[nodiscard]] f32 vertical_velocity_at(f32 x, f32 z) const noexcept; // d(h+b+p)/dt, last step
    [[nodiscard]] f32 foam_at(f32 x, f32 z) const noexcept;
    [[nodiscard]] f32 breaking_at(f32 x, f32 z) const noexcept;

    [[nodiscard]] f64 total_volume() const noexcept;          // sum h * dx^2
    [[nodiscard]] f64 total_energy() const noexcept;          // kinetic + potential (rho = 1)
    [[nodiscard]] f64 recentered_volume() const noexcept { return recentered_volume_; }
    [[nodiscard]] const ShallowWaterStats& stats() const noexcept { return stats_; }
    [[nodiscard]] f64 time() const noexcept { return time_; }

private:
    ShallowWaterConfig config_{};
    BathymetryFn bathymetry_fn_;
    std::vector<f32> h_, hu_, hv_, b_, p_, foam_, breaking_, eta_prev_, deta_dt_;
    std::vector<u8> is_breaking_;
    std::vector<f32> scratch_;
    ShallowWaterStats stats_{};
    f64 time_ = 0.0;
    f64 recentered_volume_ = 0.0;
};

} // namespace nova::physics
