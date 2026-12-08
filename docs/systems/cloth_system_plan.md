# NOVA-LuminaRT — Cloth System: Implementation Plan

Audience: the engineer/model implementing this. Read fully before writing code.
Status of this document: authoritative spec. If something here is wrong, stop and report; do not silently deviate.

---

## 0. Ground rules (must follow)

1. **No git.** The repo is not under version control. Before editing any existing file, copy it to
   `_backup_sky_2026-11-27/cloth/<same-relative-path>`.
2. **Another agent edits the same files concurrently.** Re-read a file right before editing it. Edit in place
   (read-modify-write with exact-match replacements), never rewrite a whole existing file from memory.
3. **Line endings:** most `apps/guerrilla/studio/*.inl` files are CRLF; most `engine/**` files are LF.
   Preserve whatever the file already uses. New files: LF.
4. **Units are SI everywhere** (m, kg, s, N). No "magic" scale factors. Every material number has a unit in its name
   or comment.
5. **UI text is ASCII only** (the UI font has no glyphs above 0x7E: no em dash, no degree sign; write `deg`).
   No brand / product names in UI strings. Use theme tokens (`theme.font_*`, `col_accent`, ...), never hardcoded
   font sizes or colours.
6. **No per-step heap allocation** in the solver hot path. Pre-size buffers on create / topology change.
7. **Determinism:** same inputs -> bit-identical outputs (fixed iteration order, no unordered_map iteration in the
   solver, parallel work must write disjoint data).
8. Keep the current public API `nova::physics::ClothSimulation` compiling and its existing test
   (`tests/physics_tests.cpp`, "cloth remains constrained and falls under gravity") passing until Phase 2
   removes its last user. Implement it as a thin adapter over the new solver in Phase 0.
9. Every phase ends with: all physics tests passing (`ctest`), the studio building, and a short written report
   (what changed, test numbers, known gaps).

## 1. Current state (as of 2026-11-27)

- `engine/physics/include/nova/physics/cloth.hpp`, `engine/physics/src/cloth.cpp` (~200 lines):
  Verlet + distance constraints (structural/shear/bend) on a **rectangular grid only**; sphere colliders and a
  ground plane; constant wind force; `damping` is a per-frame velocity scale.
- Stiffness depends on `solver_iterations` and the timestep (not a material property).
- No self-collision, no mesh colliders, no friction, no aerodynamics, no materials.
- Studio (`apps/guerrilla/studio`):
  - single global instance `cloth_sim_` / `cloth_cfg` in `02_scenes_benchmark.inl` (lines ~244-246);
  - `spawn_cloth()` and `sync_cloth_mesh()` in `03_spawners_poly_edit.inl` (~1381-1430);
  - stepped in `step_live_simulations()` in `04_physics_audio.inl` (~1415): **bug** — every visible
    `EntityKind::Cloth` entity steps the same global sim, so N cloth entities step it N times per frame;
  - inspector controls in `08_ui_inspector.inl` (~2093-2120), wind window in `13_ui_floating_windows.inl` (~299);
  - wind settings struct `WindEnvironmentConfig` in `02_scenes_benchmark.inl` (`strength` is 0..100, not m/s).
- Useful existing pieces: `WorldRenderer::mesh_collision_proxy(MeshId)` / `vgeo_collision_proxy(VGeoId)` give CPU
  triangle soups of any mesh; `WorldRenderer::mesh_source(MeshId)` gives full `MeshData` (with UVs);
  `renderer::PolyMesh` + edit-mode face selection exist; `engine/jobs` has a job system; Jolt via
  `physics::RigidBodyWorld`.

## 2. Goals and measurable acceptance criteria

The goal is a production cloth tool whose realism is **measured**, not asserted. "Done" means the tests in section 6
pass with the stated tolerances.

| ID | Criterion | Target |
|----|-----------|--------|
| G1 | Stiffness independent of substep count | steady-state sag differs < 2 % between 10, 20, 40 substeps |
| G2 | Independent of frame rate | sag differs < 3 % between 60, 120, 240 Hz |
| G3 | Real material response | cantilever bending length within 10 % of the Peirce formula; stretch under own weight within 10 % of analytic |
| G4 | Drape ordering | Cusick drape coefficient ordering silk < cotton < denim < leather, each inside its listed range |
| G5 | Collisions | no vertex closer than 0.1 x thickness to a collider after any step; zero self-intersections after settling in the fold test |
| G6 | Aerodynamics | falling sheet terminal velocity within 10 % of analytic |
| G7 | Determinism | two identical runs are bit-identical |
| G8 | Performance (CPU, Phase 1) | 10 k vertices, 10 substeps, self-collision on: <= 4 ms per 1/60 s step on RTX 4070 Ti workstation CPU using the job system |
| G9 | Performance (GPU, Phase 3) | 100 k simulated vertices total in a scene at 60 fps, cloth <= 2 ms GPU |

## 3. Architecture

New files (all under `engine/physics/`):

```
include/nova/physics/cloth/cloth_types.hpp       // ClothMaterial, ClothMeshDesc, ClothPaintMaps, ClothCollider*
include/nova/physics/cloth/cloth_materials.hpp   // built-in fabric library (data only)
include/nova/physics/cloth/cloth_solver.hpp      // ClothInstance + ClothSolverSettings (single cloth)
include/nova/physics/cloth/cloth_world.hpp       // ClothWorld: many instances, colliders, wind, fixed step
src/cloth/cloth_materials.cpp
src/cloth/cloth_topology.cpp                     // welding, edges, bending pairs, rest frames, graph colouring
src/cloth/cloth_solver.cpp                       // XPBD substep loop
src/cloth/cloth_constraints.cpp                  // stretch/shear (triangle), bending (edge), pins, tethers
src/cloth/cloth_collision.cpp                    // primitives, mesh BVH/SDF, self-collision, friction
src/cloth/cloth_aero.cpp                         // per-triangle drag + lift
src/cloth/cloth_world.cpp
tests/cloth_tests.cpp                            // register in engine/physics/CMakeLists.txt test list
```

Add the sources to `nova_add_module(physics SOURCES ...)` in `engine/physics/CMakeLists.txt` and add
`cloth_tests` to the `foreach(test_name ...)` list.

### 3.1 Data layout (SoA, preallocated)

```cpp
struct ClothInstance {
    // per vertex
    std::vector<math::Vec3> x, x_prev, v, x_pred, rest_pos;
    std::vector<f32> inv_mass;            // 0 = pinned/kinematic
    std::vector<f32> max_distance;        // paint map, metres from skinned/anim target (inf = free)
    std::vector<math::Vec3> anim_target;  // for skinned/animated attachment (Phase 2)
    // per triangle
    std::vector<std::array<u32,3>> tris;
    std::vector<math::Mat2> Dm_inv;       // inverse rest shape in the triangle's 2D material frame
    std::vector<f32> rest_area;           // m^2
    std::vector<f32> warp_angle;          // radians, material warp direction in the rest frame
    // per interior edge (bending)
    std::vector<std::array<u32,4>> bend;  // (e0, e1, opposite0, opposite1)
    std::vector<f32> bend_rest_angle, bend_stiffness_eff;
    // tethers (long-range attachments)
    std::vector<u32> tether_vertex, tether_anchor; std::vector<f32> tether_rest;
    // graph colouring for parallel Gauss-Seidel
    std::vector<std::vector<u32>> tri_colors, bend_colors;
    ClothMaterial material;
};
```

Material frame: per triangle, take UV (if the source mesh has UVs) as the warp/weft directions; otherwise warp =
projected world X of the rest pose. Store `warp_angle` so anisotropic stiffness is correct for arbitrary meshes.

## 4. Mathematics (implement exactly)

### 4.1 Integration: XPBD with small steps

Per frame `dt` (fixed at 1/60 s by `ClothWorld`, accumulator for variable frame rates, max 4 steps per frame):

```
h = dt / substeps                      // substeps default 10 (setting, 4..40)
for each substep:
    v += h * (g + f_ext / m)          // f_ext: aero (computed once per substep), user forces
    x_pred = x + h * v
    lambda = 0 for all constraints     // small-steps XPBD: ONE constraint iteration per substep
    project constraints once (coloured Gauss-Seidel), in this order:
        pins/attachments -> tethers (inequality) -> stretch/shear -> bending -> collisions/self -> friction
    v = (x_pred - x) / h
    x = x_pred
    apply damping (4.6)
```

XPBD update for constraint C with gradient(s) dC_i, compliance alpha (= 1/stiffness in the constraint's units):

```
alpha_t = alpha / h^2
d_lambda = (-C - alpha_t * lambda) / ( sum_i w_i |dC_i|^2 + alpha_t )
x_i += w_i * dC_i * d_lambda ;  lambda += d_lambda
```

(Macklin, Muller, Chentanez 2016 "XPBD"; Macklin et al. 2019 "Small Steps in Physics Simulation".)

### 4.2 Mass

Lumped: `m_i = rho_A * sum(A_t / 3)` over triangles touching vertex i. `rho_A` in kg/m^2 = (g/m^2) / 1000.
Pinned vertices: `inv_mass = 0`.

### 4.3 Membrane: anisotropic stretch + shear (per triangle)

Deformation gradient `F = Ds * Dm_inv` (3x2), `Ds = [x1-x0, x2-x0]`. Columns `f_u, f_v` are the warp and weft
directions in the deformed state (rotate Dm frame by `warp_angle` at build time so column 0 is the warp).

Three constraints per triangle (energy E = 0.5 * k * A * eps^2 -> C = sqrt(A) * eps, alpha = 1/k):

| Constraint | C | stiffness k (N/m) |
|---|---|---|
| warp stretch | sqrt(A) * (|f_u| - 1) | `stretch_warp` |
| weft stretch | sqrt(A) * (|f_v| - 1) | `stretch_weft` |
| shear | sqrt(A) * (f_u . f_v) / (|f_u| |f_v|) | `shear` |

Gradients: derive analytically from F (write them in a comment with the derivation); verify with a finite-difference
unit test (relative error < 1e-3).

**Strain limiting** (woven fabrics are near-inextensible at large strain): after projection, if |f_u| or |f_v|
exceeds `1 + max_strain` (material, e.g. 0.06 cotton, 0.25 knit), apply an additional hard (alpha = 0) correction
back to the limit.

### 4.4 Bending: discrete shells (Grinspun et al. 2003), anisotropic

For interior edge e with adjacent triangles areas A1, A2 and dihedral angle theta (signed, computed with atan2 for
robustness):

```
E_b = 0.5 * k_b * (theta - theta_rest)^2,   k_b = B_eff * 3 * |e|^2 / (A1 + A2)
C = theta - theta_rest,   alpha = 1 / k_b
B_eff = B_warp * cos^2(phi) + B_weft * sin^2(phi)   // phi = angle between e and the warp direction
```

B in N*m (bending rigidity per unit width). Use the standard dihedral-angle gradient (Bridson et al. 2003).

### 4.5 Long-range attachments (tethers)

For every free vertex, find the nearest pinned vertex by geodesic distance on the rest mesh (Dijkstra over edges).
Inequality constraint `C = |x - x_anchor| - 1.05 * geodesic_rest` (only when > 0, alpha = 0). Prevents
super-elastic stretch of long hanging cloth at low substep counts (Kim, Chentanez, Muller 2012).

### 4.6 Damping

Physical damping only, no per-frame velocity scale:
- Constraint damping (XPBD with beta, Macklin 2016 eq. 26): `gamma = alpha_t * beta / h`, use
  `d_lambda = (-C - alpha_t*lambda - gamma * dC.(x - x_prev_substep)) / ((1+gamma) * sum w|dC|^2 + alpha_t)`,
  `beta` from material (`damping_ratio`).
- Air: handled by aerodynamics (4.7). No other damping.

### 4.7 Aerodynamics (per triangle, once per substep)

```
v_rel = v_wind(x_c, t) - (v0+v1+v2)/3          // x_c: triangle centroid
n = unit normal; A = current area; vn = v_rel . n
F_drag = 0.5 * rho_air * C_d * A * |vn| * vn * n
v_t = v_rel - vn * n
F_lift = 0.5 * rho_air * C_l * A * |vn| * v_t   // simple lift, sign-safe, zero when edge-on
F = F_drag + F_lift, add F/3 to each vertex
rho_air = 1.225 kg/m^3, C_d = 1.2 (material may override), C_l = 0.3
```

`v_wind(x,t)` comes from `ClothWorld` (callback or sampled field). Studio mapping of
`WindEnvironmentConfig::strength` (0..100) to metres per second: `speed_mps = 0.30 * strength`
(18 -> 5.4 m/s gentle breeze, 50 -> 15 m/s, 85 -> 25.5 m/s storm). Gusts/turbulence: reuse the studio's existing
variation and curl-turbulence parameters, evaluated per triangle centroid.

### 4.8 Collision

All contacts use the cloth `thickness` (material) plus a collider margin.

- **Primitives:** plane, sphere, capsule, oriented box. Project `x_pred` to the surface + thickness.
- **Arbitrary meshes:** build a BVH (or a narrow-band SDF grid, 2-5 cm cells) from
  `CollisionMeshProxy` (positions/indices in the entity's local space + the entity transform). Static meshes:
  build once and cache by MeshId. Skinned/animated characters: capsule set (Phase 1), SDF later.
- **Continuous:** test the segment `x -> x_pred` against colliders (ray vs triangle / swept sphere) when
  `|x_pred - x| > 0.5 * thickness`; place the vertex at the first hit + thickness.
- **Friction (Coulomb, positional):** after the normal correction `d_n`, tangential displacement `d_t` relative to
  the collider; if `|d_t| < mu_s * d_n` remove it fully, else scale by `min(mu_k * d_n / |d_t|, 1)`.
- **Self-collision:** spatial hash (cell = 2 * thickness, rebuilt each substep with counting sort, no allocation),
  vertex-triangle and edge-edge proximity within thickness, repulsion constraint pushing apart to thickness,
  skip pairs sharing a vertex / 1-ring neighbours. Add CCD on vertex-triangle when relative motion > thickness.
- **Rigid coupling (Jolt):** Phase 1 one-way (Jolt bodies are colliders). Phase 2 two-way: accumulate the
  contact impulses `sum(m_i * dx_i / h)` per body and apply via `RigidBodyWorld` (`add_impulse` at point).

### 4.9 Topology from an arbitrary mesh

Input: `MeshData` (or `PolyMesh` triangulated) + optional per-vertex paint maps. Weld positions (relative epsilon
1e-6 of bbox diagonal), keep UV seams as material-frame data only. Reject non-manifold edges for bending (skip
the bend constraint, log a count). Build: unique edges, interior edge quads for bending, rest `Dm_inv`, areas, warp
angles, graph colouring (greedy, deterministic vertex order) for triangles and bend pairs.

## 5. Fabric library (initial values; must be validated by tests T5/T6)

Values are order-of-magnitude starting points from Kawabata (KES-F) style measurements; they are expected to be
tuned so that T5 (bending length) and T6 (drape) land in the published ranges. Record the final tuned values and the
measured test outputs in `docs/systems/cloth_materials.md`.

| Fabric | rho_A (g/m^2) | stretch warp/weft (N/m) | shear (N/m) | bending warp/weft (uN*m) | max strain | thickness (mm) | mu_s / mu_k | Cusick DC range |
|---|---|---|---|---|---|---|---|---|
| Silk (charmeuse) | 60 | 800 / 600 | 15 | 0.3 / 0.2 | 0.05 | 0.25 | 0.25 / 0.20 | 0.20 - 0.40 |
| Cotton (shirting) | 120 | 3000 / 2000 | 40 | 2.0 / 1.5 | 0.06 | 0.35 | 0.45 / 0.35 | 0.45 - 0.65 |
| Linen | 180 | 5000 / 4000 | 60 | 6.0 / 5.0 | 0.04 | 0.45 | 0.50 / 0.40 | 0.60 - 0.75 |
| Denim (12 oz) | 400 | 8000 / 6000 | 120 | 20 / 15 | 0.04 | 0.80 | 0.55 / 0.45 | 0.70 - 0.90 |
| Jersey knit | 160 | 150 / 80 | 10 | 1.0 / 0.8 | 0.30 | 0.60 | 0.50 / 0.40 | 0.25 - 0.45 |
| Wool (suiting) | 250 | 2500 / 2000 | 50 | 8.0 / 6.0 | 0.08 | 0.70 | 0.55 / 0.45 | 0.55 - 0.75 |
| Leather (1 mm) | 700 | 20000 / 20000 | 600 | 150 / 150 | 0.10 | 1.0 | 0.60 / 0.50 | 0.85 - 0.97 |
| Canvas / sail | 300 | 15000 / 12000 | 200 | 30 / 25 | 0.02 | 0.60 | 0.50 / 0.40 | 0.80 - 0.95 |
| Nylon flag | 70 | 2500 / 2500 | 30 | 0.8 / 0.8 | 0.03 | 0.15 | 0.30 / 0.25 | 0.25 - 0.45 |

`ClothMaterial` also has `damping_ratio` (default 0.02), `C_d`, `C_l`, and a `name`. Users can copy and edit a
material in the inspector (Phase 2).

## 6. Tests (engine/physics/tests/cloth_tests.cpp)

Use the same lightweight `CHECK` style as `fracture_runtime_tests.cpp`. Print the measured numbers.

| ID | Setup | Pass condition |
|----|-------|----------------|
| T0 | Finite-difference check of every constraint gradient (random configurations) | relative error < 1e-3 |
| T1 | 1 x 1 m cotton, top edge pinned, 3 s settle; substeps 10/20/40 | max sag differs < 2 % |
| T2 | Same, frame rate 60/120/240 Hz | < 3 % |
| T3 | Free fall, no constraints, 1 s | position error vs 0.5 g t^2 < 0.1 %; with constraints, no energy gain over 10 s undamped |
| T4 | 0.2 x 1 m strip hanging from top edge | max warp strain within 10 % of rho_A * g * L / k_warp (linear regime, use soft test material) |
| T5 | Cantilever (Peirce / ASTM D1388): 2.5 cm wide strip slid over a ledge until tip drop angle = 41.5 deg | overhang length within 10 % of 2c, c = (B / (rho_A * g))^(1/3) |
| T6 | Cusick drape: 30 cm disc specimen on an 18 cm support disc, settle 5 s | DC = (A_shadow - A_support) / (A_specimen - A_support) inside the table range for silk, cotton, denim, leather, and ordered |
| T7 | Cloth dropped on sphere, capsule, box, and a mesh (icosphere proxy) | no vertex within 0.1 * thickness inside any collider after every step |
| T8 | Fold test: sheet dropped onto a thin rod so it folds onto itself, 5 s | zero triangle-triangle intersections (brute force) at the end |
| T9 | Determinism: run T6 twice | bit-identical positions |
| T10 | Horizontal 1 x 1 m nylon sheet falling, constraints stiff | terminal speed within 10 % of sqrt(2 m g / (rho_air C_d A)) |
| T11 | Performance: 100 x 100 grid, 10 substeps, self-collision on, 300 steps | print ms/step; fail only if > 3x the G8 target (machine variance) |
| T12 | Legacy adapter: existing `physics_tests.cpp` cloth test | passes unchanged |

## 7. Phases

### Phase 0 — Core solver (CPU, single cloth)  [first]

Deliver: sections 3-4.7, 4.8 primitives (plane/sphere/capsule/box) with friction and CCD, fabric library,
`ClothInstance` built from a grid or any `MeshData`, legacy `ClothSimulation` adapter, tests T0-T7 (mesh part of T7
can wait), T9, T10, T12.
Done when: those tests pass; studio still builds and the existing banner cloth still spawns and moves.

### Phase 1 — Real scenes

Deliver: `ClothWorld` (many instances, fixed-step accumulator, job-system parallelism over coloured batches and over
instances, sleeping when max velocity < 1 mm/s for 1 s), mesh colliders from `CollisionMeshProxy` with cached BVH,
self-collision, one-way Jolt coupling, tests T6 complete, T7 mesh, T8, T11.

### Phase 2 — Studio tool (replaces the test banner)

- Replace the global `cloth_sim_` / `cloth_cfg` with a per-entity cloth component (store an index into
  `ClothWorld` on `CraftEntity`); fixes the N-times stepping bug.
- "Make Cloth" from faces selected in mesh edit mode (Tab): builds a cloth from the selection's real triangles
  (UVs kept); unselected boundary vertices become pins.
- Paint maps in the viewport: pin (0/1), max distance (m), stiffness scale (0..1). Brush radius/strength, mirror.
- Inspector: material dropdown (library + "Custom"), substeps, thickness, self-collision on/off, wind response,
  "Reset to rest pose". Use the existing design-system components only.
- Attachment to animated/skinned meshes via `anim_target` + max-distance map.
- Two-way Jolt coupling.
- Persistence: save cloth component + paint maps + material in the scene file; load restores it.
- Bake: record N seconds to a cache, scrub/replay, export as GLB morph/vertex animation (useful for Fab assets).

### Phase 3 — GPU solver

Port the substep loop to compute shaders (Slang, engine RHI): coloured Gauss-Seidel batches per dispatch, aero and
self-collision hash on GPU, vertices written straight into the render vertex buffer (no CPU round trip). CPU path
stays as the reference implementation; add a test comparing CPU vs GPU after 120 steps (max deviation < 1 mm).
Target G9.

### Phase 4 — Differentiators

- Wetness: coupling with water/buoyancy; wet fraction per vertex increases `rho_A` (up to +150 %), increases
  friction, reduces bending; renderer darkens albedo / lowers roughness via a per-vertex attribute.
- Tearing: when strain exceeds `tear_strain` (material), split vertices along the edge, rebuild local topology;
  hooks into the fracture/ballistic events (bullet holes in flags).
- Wrinkle detail: compression map from `|f_u|, |f_v| < 1` drives a tiling wrinkle normal map intensity.
- Fabric shading: map the material to the OpenPBR sheen/fuzz parameters already supported by the renderer.
- Published realism report: T5/T6 numbers per fabric in `docs/systems/cloth_materials.md`.

## 8. Out of scope (for now)

2D pattern/sewing garment authoring, machine-learned cloth, cloth-cloth constraints between separate assets,
network replication. Keep the data model compatible with them (do not hard-code single-layer assumptions).

## 9. Report template (end of each phase)

```
Phase N report
- Files added/changed: ...
- Tests: T# name: measured value (target) PASS/FAIL ...
- Performance: ...
- Known gaps / deviations from the plan and why: ...
```
