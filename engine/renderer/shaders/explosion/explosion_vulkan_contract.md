# Explosion module: Vulkan integration contract

## Scope and truthful limits

This module is a drop-in simulation/control layer plus GLSL 450 source. It makes no Vulkan calls and includes no Vulkan headers. The host editor/renderer must create the GPU images, compile the shaders, bind descriptors, dispatch the listed passes, insert image barriers, and composite the volume. The fluid solver is a coarse real-time low-Mach approximation (semi-Lagrangian advection + pressure projection + buoyancy + vorticity confinement + scalar combustion); the blast front, camera shock and audio propagation are effects/events, not a detonation-wave CFD solver.

The 3D field is shared by up to six injection sources in one world-space domain. Nearby blasts naturally mix. A source packet is consumed once by `consume_gpu_plan()`; after injection, the GPU field evolves independently. Keep each active blast inside `ExplosionConfig::domain`. For detailed local shots, shrink the domain around the impact instead of using a very large level-wide box.

## GPU images

Create all images as 3D images with dimensions `plan.resolution` cubed, one mip, one sample, and `VK_IMAGE_LAYOUT_GENERAL` while computing:

| Image | Count | Shader format | Channels |
|---|---:|---|---|
| Velocity A/B | 2 | `rgba16f` | xyz velocity in engine units/s; w unused |
| State A/B | 2 | `rgba16f` | x smoke density, y normalized temperature, z fuel, w soot |
| Pressure A/B | 2 | `r32f` | pressure scalar |
| Divergence | 1 | `r32f` | velocity divergence |

Clear all images at creation. `Initialize` in the plan also clears both velocity/state/pressure sets and the divergence image before first use; it is safe to use the plan initialization even if the host already cleared them. RGBA16F storage-image support must be checked on the selected Vulkan physical device (including `shaderStorageImageExtendedFormats` where required by the implementation). Pressure/divergence use R32F to avoid an R16F storage-image requirement. Use linear filtering for the sampled 3D velocity and state images; use nearest/texel fetch for pressure and divergence.

Memory for these seven images is approximately 88 MiB at 128^3, 37 MiB at 96^3, and 11 MiB at 64^3 (before driver allocation/alignment). The 128^3 option is intentionally expensive; do not allocate one set per explosion.

## Shared compute descriptor set (set 0)

Use the same descriptor-set layout for the compute pipelines. Bind the images chosen by each `ExplosionDispatch`'s A/B slots:

| Binding | Type | Resource |
|---:|---|---|
| 0 | combined image sampler, 3D | velocity read |
| 1 | combined image sampler, 3D | state read |
| 2 | combined image sampler, 3D | pressure read |
| 3 | reserved / unused | may omit if not present in the pipeline layout |
| 4 | storage image, 3D, `rgba16f` | velocity write |
| 5 | storage image, 3D, `rgba16f` | state write |
| 6 | storage image, 3D, `r32f` | pressure write |
| 7 | storage image, 3D, `r32f` | divergence read or write, according to pass |
| 8 | storage buffer, std430 | `plan.sources`; allocate at least 384 bytes (six 64-byte records) and upload the active records for Inject |
| 9 | uniform buffer, std140 | `plan.uniforms`, 80 bytes |

Unused bindings need not be statically declared by a particular shader; all declared descriptors must match the layout and be valid when accessed. Binding 7 has the same storage-image descriptor type in the divergence and pressure shaders: `explosion_divergence.comp` writes it and `explosion_pressure.comp` reads it with `imageLoad`.

The 80-byte C++ UBO layout is five 16-byte vectors in this order: `domain_min`, `domain_size`, `dims_source_count`, `dt_vorticity_buoyancy_cooling`, `dissipation`. This matches the std140 blocks in the compute shaders.

The source storage buffer contains four std430 `vec4`s per source (64 bytes): center/radius, impulse/heat, smoke/fuel/soot/preset, age/seed/metadata. The public C++ struct is `ExplosionGpuSource`.

## Compute pass mapping and push constants

All compute shaders use an 8x8x8 local size. Dispatch `workgroups_x/y/z` from the plan. The four-byte push-constant value is `dispatch.shader_mode`. Default pressure iterations are 8/14/22 for low/medium/high quality; configuration may tune 4–80 iterations. The high grid is costly: benchmark on target hardware and consider dispatching the fluid solver at 30 Hz while rendering at 60 Hz.

| Plan pass | Shader | Mode / notes |
|---|---|---|
| `Initialize` | `explosion_initialize.comp` | Two dispatches: mode 0 writes A slots and clears divergence; mode 1 writes B slots. Use the `velocity_write`, `scalar_write`, and `pressure_write` values. |
| `Inject` | `explosion_inject.comp` | Only emitted when `source_count > 0`; bind the source buffer and copy read fields into the write fields while adding each burst. |
| `AdvectVelocity` | `explosion_advect.comp` | mode 0; advect velocity, add thermal buoyancy and decay. |
| `Vorticity` | `explosion_vorticity.comp` | Rebuild curls lost in semi-Lagrangian advection. |
| `Divergence` | `explosion_divergence.comp` | Writes binding 7. |
| `PressureClear` | `explosion_pressure.comp` | mode 0; clear pressure slot selected by `pressure_write`. |
| `PressureJacobi` | `explosion_pressure.comp` | mode 1; each iteration reads `pressure_read`, writes `pressure_write`; `iteration` is for diagnostics only. |
| `ProjectVelocity` | `explosion_project.comp` | Subtract pressure gradient from the current velocity. |
| `AdvectScalars` | `explosion_advect.comp` | mode 1; advect smoke, temperature, fuel and soot. |
| `Combustion` | `explosion_reaction.comp` | Burn fuel, release heat/smoke/soot, cool and dissipate. |

After every dispatch that writes an image read by the next pass, insert a compute-stage image memory barrier (shader write -> shader read, `GENERAL` -> `GENERAL`). The pressure Jacobi loop needs this barrier on each ping-pong iteration. The final compute outputs can transition to shader-read-only for the volume pass; restore `GENERAL` before the next compute frame. Keep the current A/B slots in the host or consume the slots from each pass in sequence.

## Volume composite

`explosion_volume.frag` is a full-screen fragment shader. Bind set 1 binding 0 = current velocity 3D sampler, binding 1 = current state 3D sampler, binding 2 = `RenderParams` UBO. The block contains, in order: inverse view-projection matrix, camera world position, domain min, domain size, light direction/intensity, light color, ambient/anisotropy, viewport width/height/grid-resolution/extinction multiplier, and integer ray-step count/frame index. Use 48–384 ray steps depending on quality, an HDR target, and premultiplied-alpha blending (`ONE`, `ONE_MINUS_SRC_ALPHA`). Supply inverse VP in the same Vulkan clip-depth convention used by the renderer; the shader reconstructs near/far points from depth 0/1.

This ray marcher includes thermal emission, soot-tinted extinction, density-gradient normals, a four-tap self-shadow estimate and anisotropic phase scattering. It is intentionally an overlay: render the scene background separately.

## Particles and side effects

CPU particles are fixed-capacity and deterministic. Pack active entries for `explosion_particles.vert` as per-instance position, linear HDR color, size, and normalized age (`age / lifetime`); supply view-projection, camera-right and camera-up. Draw as camera-facing quads with the matching fragment shader. Bomb positions from `fx.bombs()` can use a separate simple mesh/line.

Use `fx.visuals(count)` to feed point lights, shockwave rings and camera shake; use `fx.consume_audio_cues()` to schedule sound at `delay_seconds`. Attach a `DestructionSim` with `attach_destructibles()` to forward the blast impulse; keep its `world_scale` consistent with the explosion module. The module does not create audio voices, camera effects or Vulkan resources itself.

## Build and verification

Compile C++23 with the engine include directories and doctest. Compile every `.comp`, `.vert`, and `.frag` file for Vulkan 1.2 or newer. This deliverable could not be compiled here because the environment has neither a C++ compiler nor a GLSL/SPIR-V compiler; run both the C++ doctest suite and shader validation in the NOVA-LuminaRT build before shipping.
