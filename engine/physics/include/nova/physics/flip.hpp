#pragma once
// NOVA Local FLIP / APIC Fluid Solver (WP4 — Hero Splashes & Impacts)
//
// Physics & Mathematics Contract:
//   - Staggered MAC grid (Harlow & Welch 1965; Bridson 2015) over a local 3D domain
//     [origin, origin + (nx, ny, nz) * cell_size], spawned only around hero events
//     (rigid body impact, underwater explosion, wave hitting rock). Zero cost when idle.
//   - Velocity components live on cell faces:
//       u(i, j, k) at (i,       j + 0.5, k + 0.5) * dx,  i in [0, nx], j in [0, ny), k in [0, nz)
//       v(i, j, k) at (i + 0.5, j,       k + 0.5) * dx,  i in [0, nx), j in [0, ny], k in [0, nz)
//       w(i, j, k) at (i + 0.5, j + 0.5, k      ) * dx,  i in [0, nx), j in [0, ny), k in [0, nz]
//   - Pressure p(i, j, k) and cell classification (Air / Fluid / Solid) live at cell centers
//     (i + 0.5, j + 0.5, k + 0.5) * dx.
//   - Particles: 8 particles per fluid cell (2x2x2 seeding, each carrying volume V_p = dx^3 / 8).
//     Particle-to-Grid (P2G) and Grid-to-Particle (G2P) use trilinear hat weights on each MAC
//     axis with FLIP/PIC velocity blending (default flip_ratio = 0.97) and optional APIC affine
//     velocity matrices (Jiang et al. 2015).
//   - Incompressibility (div u = 0):
//       Solve the symmetric positive-definite Poisson system A p = rhs on Fluid cells with
//       Dirichlet p = 0 in Air cells and Neumann (u_face = u_solid) on Solid faces using
//       Modified Incomplete Cholesky MIC(0)-preconditioned Conjugate Gradient (Bridson 2015).
//       Then u^{n+1} = u* - (dt / rho) grad p.
//   - Two-way rigid body coupling:
//       Solids are represented by analytic/convex-hull SDFs with linear & angular velocity.
//       Solid faces enforce u_face . n = u_solid . n; integrated fluid pressure on solid-fluid
//       faces returns net hydrodynamic force (N) and torque (N*m) on each solid body.
//   - Heightfield (SWE) handoff:
//       seed_from_shallow_water() populates FLIP particles from a ShallowWaterSim sub-region;
//       transfer_to_shallow_water() returns particle volume and horizontal momentum back into
//       the SWE grid while conserving total water volume within < 0.5%.
//   - Units: SI everywhere (metres, seconds, kg/m^3, Pa, N, N*m).
//   - Invariants:
//       * Particle count is strictly bounded by max_particles.
//       * All velocities, positions, and pressures remain finite (no NaN/Inf).
//       * Hydrostatic tank at rest has max spurious speed < 1e-3 m/s.
//       * Volume is conserved within < 1% in closed/open splash tests and < 0.5% on SWE handoff.

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace nova::physics {

class ShallowWaterSim;
class WhitewaterSim;

enum class FlipCellType : u8 {
    Air = 0,
    Fluid = 1,
    Solid = 2,
};

struct FlipConfig {
    u32 nx = 32;
    u32 ny = 32;
    u32 nz = 32;
    f32 cell_size = 0.1f;                     // dx (m)
    math::Vec3 origin{0.0f, 0.0f, 0.0f};      // world-space minimum corner (m)
    f32 gravity = 9.81f;                      // downward acceleration (m/s^2)
    f32 density = 1000.0f;                    // fluid density rho (kg/m^3)
    f32 flip_ratio = 0.97f;                   // 0 = pure PIC, 1 = pure FLIP (default 0.97)
    bool use_apic = false;                    // optional APIC affine momentum transfer
    f32 cfl = 0.8f;                           // max CFL per substep
    u32 max_substeps = 8;
    u32 max_cg_iters = 80;
    f32 cg_tolerance = 1e-6f;
    f32 mic_tau = 0.97f;                      // MIC(0) tuning constant (Bridson 2015)
    u32 particles_per_cell = 8;               // 2x2x2 per fluid cell
    u32 max_particles = 262144;
    bool open_top = true;                     // +Y boundary is Air (open) when true
    bool open_sides = false;                  // +/-X, +/-Z boundaries are solid walls when false
};

struct FlipParticle {
    math::Vec3 pos{0.0f, 0.0f, 0.0f};
    math::Vec3 vel{0.0f, 0.0f, 0.0f};
    // Optional APIC affine velocity rows (cx, cy, cz)
    math::Vec3 cx{0.0f, 0.0f, 0.0f};
    math::Vec3 cy{0.0f, 0.0f, 0.0f};
    math::Vec3 cz{0.0f, 0.0f, 0.0f};
    f32 volume = 0.0f;                        // exact volume carried by this particle (m^3)
};

enum class FlipSolidKind : u8 {
    Sphere = 0,
    Box = 1,
    ConvexPlanes = 2,
};

struct FlipSolidPlane {
    math::Vec3 normal{0.0f, 1.0f, 0.0f};      // outward unit normal
    f32 d = 0.0f;                             // plane equation: dot(n, x) - d <= 0 is inside
};

struct FlipSolidBody {
    u32 id = 0;
    FlipSolidKind kind = FlipSolidKind::Sphere;
    math::Vec3 center{0.0f, 0.0f, 0.0f};
    math::Vec3 half_extents{0.5f, 0.5f, 0.5f}; // Box half-extents (m); Sphere uses .x as radius
    math::Vec3 linear_vel{0.0f, 0.0f, 0.0f};   // m/s
    math::Vec3 angular_vel{0.0f, 0.0f, 0.0f};  // rad/s
    std::vector<FlipSolidPlane> planes;        // ConvexPlanes: signed distance = max_i (dot(n_i, x) - d_i)

    [[nodiscard]] f32 signed_distance(math::Vec3 p) const noexcept;
    [[nodiscard]] math::Vec3 velocity_at(math::Vec3 p) const noexcept;
};

struct FlipBodyForce {
    u32 body_id = 0;
    math::Vec3 force{0.0f, 0.0f, 0.0f};       // N
    math::Vec3 torque{0.0f, 0.0f, 0.0f};      // N*m
};

struct FlipSurfaceMesh {
    std::vector<math::Vec3> vertices;
    std::vector<math::Vec3> normals;
    std::vector<u32> indices;
};

struct FlipStats {
    u32 particle_count = 0;
    u32 fluid_cells = 0;
    u32 last_substeps = 0;
    u32 last_cg_iters = 0;
    f32 last_cg_residual = 0.0f;
    f32 max_speed = 0.0f;
    f32 total_volume = 0.0f;                  // sum of particle volumes (m^3)
    f32 grid_volume = 0.0f;                   // fluid_cells * dx^3 (m^3)
};

class FlipSim {
public:
    explicit FlipSim(const FlipConfig& cfg = {});

    void reset();
    void clear_particles();

    // Seed fluid particles inside an axis-aligned box [bmin, bmax] (world coords, m)
    // with 2x2x2 jitter-free stratified placement per cell (8 particles/cell).
    void seed_box(math::Vec3 bmin, math::Vec3 bmax, math::Vec3 initial_vel = {0.0f, 0.0f, 0.0f}, bool jitter = false);

    // Seed fluid particles from a ShallowWaterSim over the FLIP horizontal footprint.
    // Returns total fluid volume seeded (m^3).
    f32 seed_from_shallow_water(const ShallowWaterSim& swe, f32 max_depth_below_surface = 2.0f);

    // Transfer all FLIP particles back into a ShallowWaterSim (volume + horizontal momentum).
    // Returns total fluid volume transferred (m^3), conserving volume within < 0.5%.
    f32 transfer_to_shallow_water(ShallowWaterSim& swe, bool clear_after = true);

    // Emit WP3 whitewater particles (spray/foam) from high-energy splashing FLIP particles.
    u32 emit_whitewater(WhitewaterSim& ww, f32 dt, f32 sea_level) const;

    // Advance simulation by dt (seconds) with optional dynamic solid bodies.
    // Returns per-body hydrodynamic reaction forces & torques computed from fluid pressure.
    std::vector<FlipBodyForce> step(f32 dt, const std::vector<FlipSolidBody>& solids = {});

    // Offline cinematic mode: deterministic binary cache per frame + Marching Cubes surface extraction.
    [[nodiscard]] bool save_frame_cache(const std::string& path) const;
    [[nodiscard]] bool load_frame_cache(const std::string& path);
    [[nodiscard]] FlipSurfaceMesh extract_surface_mesh(f32 iso_radius_cells = 0.72f) const;

    [[nodiscard]] const FlipConfig& config() const noexcept { return cfg_; }
    [[nodiscard]] const std::vector<FlipParticle>& particles() const noexcept { return particles_; }
    [[nodiscard]] FlipStats stats() const noexcept;

    // Direct grid accessors (for verification & GPU equivalence)
    [[nodiscard]] u32 cell_index(u32 i, u32 j, u32 k) const noexcept { return (k * cfg_.ny + j) * cfg_.nx + i; }
    [[nodiscard]] u32 u_index(u32 i, u32 j, u32 k) const noexcept { return (k * cfg_.ny + j) * (cfg_.nx + 1u) + i; }
    [[nodiscard]] u32 v_index(u32 i, u32 j, u32 k) const noexcept { return (k * (cfg_.ny + 1u) + j) * cfg_.nx + i; }
    [[nodiscard]] u32 w_index(u32 i, u32 j, u32 k) const noexcept { return (k * cfg_.ny + j) * cfg_.nx + i; }

    [[nodiscard]] FlipCellType cell_type(u32 i, u32 j, u32 k) const noexcept { return cell_[cell_index(i, j, k)]; }
    [[nodiscard]] f32 pressure(u32 i, u32 j, u32 k) const noexcept { return pressure_[cell_index(i, j, k)]; }
    [[nodiscard]] f32 u_face(u32 i, u32 j, u32 k) const noexcept { return u_[u_index(i, j, k)]; }
    [[nodiscard]] f32 v_face(u32 i, u32 j, u32 k) const noexcept { return v_[v_index(i, j, k)]; }
    [[nodiscard]] f32 w_face(u32 i, u32 j, u32 k) const noexcept { return w_[w_index(i, j, k)]; }

    [[nodiscard]] math::Vec3 sample_grid_velocity(math::Vec3 world_pos) const noexcept;

private:
    void substep(f32 dt, const std::vector<FlipSolidBody>& solids, std::vector<FlipBodyForce>& out_forces);
    void classify_cells(const std::vector<FlipSolidBody>& solids);
    void particles_to_grid();
    void apply_gravity(f32 dt);
    void enforce_solid_boundaries(const std::vector<FlipSolidBody>& solids);
    void solve_pressure_mic_pcg(f32 dt, const std::vector<FlipSolidBody>& solids, std::vector<FlipBodyForce>& out_forces);
    void extrapolate_velocities(u32 layers = 2);
    void grid_to_particles_and_advect(f32 dt, const std::vector<FlipSolidBody>& solids);
    void push_particles_out_of_solids(const std::vector<FlipSolidBody>& solids);

    [[nodiscard]] f32 sample_u(math::Vec3 grid_pos) const noexcept;
    [[nodiscard]] f32 sample_v(math::Vec3 grid_pos) const noexcept;
    [[nodiscard]] f32 sample_w(math::Vec3 grid_pos) const noexcept;
    [[nodiscard]] f32 sample_du(math::Vec3 grid_pos) const noexcept;
    [[nodiscard]] f32 sample_dv(math::Vec3 grid_pos) const noexcept;
    [[nodiscard]] f32 sample_dw(math::Vec3 grid_pos) const noexcept;

    FlipConfig cfg_{};
    std::vector<FlipParticle> particles_;

    // MAC face velocities & P2G weights
    std::vector<f32> u_, v_, w_;
    std::vector<f32> u_old_, v_old_, w_old_;
    std::vector<f32> u_weight_, v_weight_, w_weight_;
    std::vector<u8> u_valid_, v_valid_, w_valid_;

    // Cell-centered fields
    std::vector<FlipCellType> cell_;
    std::vector<i32> cell_solid_idx_; // -1 if domain wall or non-solid, else index into solids
    std::vector<f32> pressure_;
    std::vector<f32> rhs_;

    // MIC(0)-PCG scratch buffers (cell-sized)
    std::vector<f32> a_diag_, a_plus_x_, a_plus_y_, a_plus_z_;
    std::vector<f32> precon_;
    std::vector<f32> cg_r_, cg_z_, cg_s_, cg_q_;

    u32 last_substeps_ = 0;
    u32 last_cg_iters_ = 0;
    f32 last_cg_residual_ = 0.0f;
};

} // namespace nova::physics
