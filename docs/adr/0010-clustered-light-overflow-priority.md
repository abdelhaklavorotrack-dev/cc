# 10. Clustered light overflow keeps the brightest lights

- Status: Accepted (reconstructed 2026-12-08 from the shipped behaviour; the original text was lost)
- Date: 2026-11-21

## Context
Punctual lights (point, spot, rect, IES) are binned into camera froxels for forward and RT shading. Each froxel
holds at most `kMaxLightsPerCluster` (64) light references (`engine/renderer/src/world_renderer_internal.hpp`),
while a scene may submit up to `kMaxSceneLights` (4096). When more lights overlap a froxel than it can hold,
some have to be dropped. Binning in submission order dropped whichever lights happened to be at the end of the
array, so a bright nearby lamp could vanish while dim distant ones survived, and the result changed when the
level's light order changed.

## Decision
- Before binning, sort lights by an importance key: peak emitted channel (`color * intensity`) divided by squared
  distance to the camera, with the distance clamped to at least `max(radius^2, 1 m^2)`. Non-finite keys become 0 so
  NaN/inf colours cannot break the strict weak ordering. `std::stable_sort` keeps equal keys in input order.
- Bin in that brightest-first order, so an overflowing froxel drops only the dimmest/most distant lights.
- The GPU light table itself stays in **input order**. Temporal ReSTIR DI stores light indices in its reservoirs;
  reordering the table every frame would make those indices point at different lights as the camera moves.
- Lights with `intensity <= 1e-4` or `range <= 1e-3` are skipped entirely.

Implementation: `engine/renderer/src/passes/frame_tlas_uniforms.inl` (light ordering and froxel binning).

## Consequences
- Overflow degrades gracefully: the visible error is a missing contribution from the least important lights.
- The sort costs O(n log n) per frame on the CPU for n ≤ 4096 lights.
- Importance is camera-relative, so which lights are dropped in a saturated froxel can change as the camera
  moves. This is intended; a stable but wrong choice would be worse.
- The cap itself is unchanged. Raising `kMaxLightsPerCluster` is a separate memory/bandwidth decision.
