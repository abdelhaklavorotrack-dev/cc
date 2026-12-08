# 15. Dynamic Influence Volumes (DIV): per-pixel instead of per-screen history invalidation

- Status: Accepted (pending GPU validation on the reference Windows machine)
- Date: 2026-12-03

## Context
Idle / still accumulation (Hybrid RT `RT_FLAG_IDLE_STILL`, PT `RT_FLAG_PT_STILL`) required the whole scene to be
exactly static: the TLAS hash (which includes skinned pose versions and every transform) and
`motion_scene_count_ == 0`. In a third-person game the player pawn is always animating (idle breathing), so the
flags were never set: the path tracer stayed at 1 spp + moving-state denoiser (cap 14 frames, 3x3 clamp from a
1-spp neighbourhood) on the entire screen, forever. Captured symptom (20261203 video): camera fixed, character
idle, residual frame-to-frame change 0.3-1.5 / 255 on static floor and walls = low-frequency "boiling".

## Decision
- `tlas_hash` is unchanged and still drives TLAS rebuilds.
- New `world_hash` = TLAS minus movers. Movers: skinned / deforming instances and anything that ever moved
  (tracked by motion key in `RtState::div_last_move`). Identity, material and BLAS of every instance still count.
- Each mover that moved in the last 45 frames uploads a bounding sphere (≤ 3 after greedy smallest-union merge)
  in `FrameData::dyn_influence`. Radius > 48 m, or an untrackable mover, falls back to the old global reset.
- `nova_dyn_class(px, p)` (01_common_sky.slang): 2 = pixel is a moving object (object motion), 1 = inside a mover's
  contact-AO / one-bounce sphere (1.5 r + 2 m) or its sun-shadow capsule, 0 = untouched.
  - class 0: exact progressive accumulation (unchanged algorithm).
  - class 1: moving-state reprojection with static-scene caps (24 frames, wider clamp): stable, shadow still tracks.
  - class 2: fully responsive moving-state path.
- Shadow 3-of-4 ray skip (05) is disabled for class ≥ 1. Raw Reference PT (no denoiser) keeps the strict test.

## Consequences
- Rest of the screen converges while characters animate; simulated temporal flicker ÷12, influence zone ÷1.7.
- Known bias: one-bounce light from a mover onto surfaces further than 1.5 r + 2 m is averaged over time
  (typically < 1 % of radiance for a human-sized mover). Clustered point/spot-light shadows of movers are not in
  the capsule (sun only); add a light-space capsule if a scene relies on them.
- Rollback: `_backup_div_20261203/` holds the 7 original files.
