# Simulation, audio and rendering additions

## Destructible walls

`nova/physics/destructible_wall.hpp` provides a deterministic brick-wall grid. `DestructibleWall::apply_impact` damages intersecting blocks with distance falloff and returns destroyed-block fragments with initial linear and angular velocities. The caller integrates fragments, creates render instances, and handles collision/audio effects; the physics module does not claim to be a general rigid-body engine.

## Cloth

`nova/physics/cloth.hpp` provides a Verlet, position-based cloth grid with structural, diagonal shear and bend constraints. The simulation includes pinned nodes, configurable gravity and wind acceleration, a ground plane, optional sphere colliders, triangle indices, and updated vertex normals. Call `step` once per frame and upload `positions()` / `normals()` to a dynamic mesh. Scene code should keep simulation updates on one thread.

## Spatial audio

`nova/audio/spatial_audio.hpp` provides a mono-PCM voice mixer that writes interleaved stereo floats. It applies inverse-distance attenuation, equal-power panning, source cones, a one-pole low-pass filter, and bounded Doppler pitch shift. Feed the output span from an audio-device callback. Control calls and `mix` must be serialized on the audio thread; this module does not open a device or decode files.

## Water

`nova/renderer/water.hpp` contains a four-component Gerstner-wave CPU query and tessellated water-mesh builder. The same wave parameters are uploaded to the world shader for vertex displacement and water shading. Set `WorldSettings::water.wave_height` above zero to enable swell, and use `water_height` for gameplay queries. Water geometry quality depends on mesh tessellation; the helper does not generate LODs automatically.

## Anti-aliasing and upscaling

`WorldSettings::anti_aliasing` selects Off, FXAA, TAA, or NOVA's wider-history TXAA-style temporal mode. The legacy `WorldSettings::taa = false` setting maps TAA/TXAA to FXAA for compatibility. NOVA's TXAA-style mode is not NVIDIA's proprietary TXAA. Native NVIDIA DLSS is not included because this repository does not link NGX/Streamline; selecting the reserved DLSS request does not activate an upscaler.

## NOVA studio UI

The editor now shares the `kNovaAaaTheme` semantic palette, exposes all four AA modes through its render control, and grows per-frame UI geometry buffers when panels exceed their initial capacity instead of truncating geometry. The palette is a visual theme, not a platform accessibility certification.
