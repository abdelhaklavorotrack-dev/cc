# NOVA Water — Phase 1: spectral ocean, foam, buoyancy · Phase 2: shallow water, coast, two-way coupling

```
OceanParams (wind, fetch, depth, swell) ──► OceanSimulation (CPU, exact spectrum h0)
                                              │  same h0 uploaded once
                     physics queries ◄────────┤──────────► GPU: shaders/ocean.slang
          (height, normal, velocity, foam)    │            evolve -> IFFT -> assemble + foam
                     │                                       │
             BuoyancySolver / JoltBuoyancy              modules/09_ocean_surface.slang
          (exact Archimedes + drag + slamming)          (displacement, normals, foam, SSS)
```
The GPU never generates its own spectrum, so what the player sees and what boats float on
are the same waves (GPU vs CPU difference measured at 2e-6 m).

## Physics
- **Spectrum:** JONSWAP (fetch-limited), TMA finite-depth attenuation, Donelan-Banner
  spreading blended to a narrow swell lobe, dispersion w^2 = g k tanh(k h).
- **3 cascades** (250 / 37 / 5.3 m) with disjoint wavenumber bands: no double counting, no tiling.
- **Foam:** injected where the surface folds (Jacobian < threshold), accumulated and decayed over time,
  so streaks trail behind breaking crests.
- **Buoyancy:** hydrostatic pressure integrated over the clipped hull. Exact Archimedes force and
  torque, so stability (righting / capsizing) emerges from geometry; pressure/suction drag,
  ITTC-1957 skin friction and slamming are all dissipative.

## Presets (OceanParams)
Rule: the largest cascade must be at least ~3x the peak wavelength (printed by
`ocean_spectrum_info`), otherwise the longest, most energetic waves are cut off.
`patch_size` = {L, 0.148 L, 0.0212 L}.

| Look | wind_speed | fetch_km | depth_m | swell | choppiness | L (m) | Hs realised |
|---|---|---|---|---|---|---|---|
| Calm sea | 5 | 50 | 200 | 0.2 | 0.8 | 250 | 0.76 m |
| Moderate sea | 12 | 100 | 200 | 0 | 1.0 | 250 | 2.79 m |
| Storm | 25 | 500 | 500 | 0 | 1.4 | 1000 | 12.6 m |
| Long swell | 8 | 1000 | 300 | 0.9 | 0.6 | 800 | 8.1 m (narrow spectrum: few components, high seed variance) |
| Lake | 6 | 5 | 20 | 0 | 1.0 | 250 | 0.25 m |
| Shallow bay | 10 | 30 | 4 | 0 | 0.9 | 250 | 0.81 m |

Foam threshold 0.90 (default) gives whitecap coverage close to the measured Monahan law
W = 3.84e-6 U^3.41: 1.3 % at 12 m/s (observed 1.8 %), 14 % at 25 m/s (observed 22 %).

## Use
```cpp
OceanSimulation ocean(params);                 // CPU: physics (64^2 per cascade is enough)
JoltBuoyancy buoyancy(physics.GetBodyInterface());
buoyancy.add_body(boat_id, make_hull(boat_vertices, boat_indices));
auto water = [&](f32 x, f32 z) { return WaterSurfaceSample{ocean.height_at(x, z), ocean.vertical_velocity_at(x, z)}; };

// every frame, before PhysicsSystem::Update
ocean.update(time, dt);
buoyancy.apply(water, dt);
```
GPU: create the resources from `ocean_resources(N)`, upload `pack_ocean_spectrum(...)` on parameter
change, run `build_ocean_plan(...)` dispatches each frame (checklist in `ocean_gpu.hpp`).

## Verified
| Check | Result |
|---|---|
| FFT round trip / vs naive DFT | 1.7e-13 / 1.9e-14 |
| Parseval (amplitudes == spectrum) | 7e-10 relative |
| Pierson-Moskowitz Hs | 2.15 m realised vs 2.14 m theory |
| Single wave crest Jacobian | exactly 1 - lambda*A*k |
| GPU kernels vs CPU (displacement / Jacobian / foam) | 2.0e-6 m / 1.6e-6 / 3.6e-7 |
| SPIR-V | ocean.slang + world.slang (raster & RT) pass spirv-val |
| Buoyancy, submerged box | F = rho g V exact; centre of buoyancy exact |
| Metacentric torque | within 1% of analytic (plank rights, column capsizes) |
| Jolt: boxes 250/500/750 kg/m^3 | drafts 0.250 / 0.500 / 0.750 m |
| Jolt + ocean: 12 m barge, 2.8 m Hs, 60 s | draft 0.788 m (0.800), heave/surface corr 0.977 |
| Whitecap coverage vs Monahan law | 1.3 % vs 1.8 % (12 m/s), 14 % vs 22 % (25 m/s) |
| Cost | ocean CPU 64^2x3 1.2 ms, buoyancy 0.005 ms/body |

Run: `ctest -R nova_`.

## Not done yet (host / later phases)
- `world_renderer.cpp` wiring: descriptor bindings 35-38, compute pipelines, barriers (see checklist
  in `ocean_gpu.hpp`). The shaders compile and validate but have not run on a GPU here.
- RT composite (module 08) has no ocean foam yet; the old procedural ripples still add to the normal.
- Phase 3 (whitewater particles: spray / foam / bubbles), 4 (local FLIP for hero splashes).

## Phase 2 — interactive shallow water and the coast

```
bathymetry ──► ShallowWaterSim (CPU ref, f64 shadow)  ═══ identical ═══  shaders/shallow_water.slang (GPU)
                    ▲ pressure head p                     │
 Jolt bodies ──► ShallowWaterBodyCoupler ◄── forces ──────┘
                    │
 OceanSimulation ──► CoastalWater: ocean * shoaling(depth) + SWE disturbance  ──► physics query + modules/10_coastal_surface.slang
```
- **Solver:** nonlinear shallow water, finite volume, Audusse hydrostatic reconstruction (well balanced
  over any bed and under floating bodies), MUSCL + HLL + SSP-RK2, positivity-preserving wet/dry,
  Manning friction, Kennedy (2000) breaking, advected foam, absorbing / wall / wave-maker edges,
  grid follows the camera (`recenter`).
- **Bodies push water and ride it:** a body becomes a surface-pressure footprint (waves, wakes);
  forces come from the pressure surface, so a floating body is exact Archimedes at rest and rocks
  on the waves it and others make.
- **Coast:** the FFT ocean is shoaled with linear-theory energy flux (Ks = sqrt(cg_deep/cg)), capped at
  the McCowan breaking limit H <= 0.78 d, and faded out on the beach where the shallow-water grid
  handles run-up and breaking; wet sand darkens where water recently was.

### Verified (phase 2)
| Check | Result |
|---|---|
| Lake at rest over bumpy bed + islands + body footprint | max u 2e-8 m/s, surface 1.8e-7 m |
| Mass conservation (walls) / boundary accounting | 1.3e-11 / 1.3e-11 relative |
| Stoker dam break vs exact | L1 error 0.58 % |
| Wave speed vs sqrt(gh) | 0.5 % |
| Absorbing edge reflection | 0.09 % |
| Manning decay vs analytic | 0.99036 vs 0.99036 |
| Run-up on 1:20 beach with wave maker | breaking + shore foam, no breaking in deep water, h >= 0 |
| Shoaling | Ks min 0.913 at kd 1.0 (classic curve), never above 0.78 d |
| Coupler at rest | buoyancy == weight (0.000 %), water still |
| Jolt: cube dropped into tank | draft 0.4878 m (rest 0.4878); wave reaches 5 m at 1.10 s (theory 1.13 s) |
| Jolt: box A heaves, free box B 6 m away | B moves only through the water (0.094 m/s vs 0 control) |
| GPU kernels vs CPU (600 frames breaking on slope) | dh 3.8e-6 m, momentum 1.6e-5, foam 1e-6 |
| SPIR-V | 11 kernels + world.slang raster/RT pass spirv-val |
| Cost | CPU 256^2 step 9.6 ms (reference; runtime is the GPU path), coupler 160^2 + 4 bodies 4.3 ms |

### Known limits (phase 2)
- Shallow water is non-dispersive: short waves in deep water belong to the FFT ocean; the grid is for
  coast, wakes and local interaction.
- Dry-bed fronts lag the exact Ritter tip (typical of finite volumes); the profile behind matches (1.6 %).
- Bodies taller than the reference ring is wide see a planar wave fit under their footprint.
- GPU path not run on a device here; host wiring checklist is in `shallow_water_gpu.hpp`.
