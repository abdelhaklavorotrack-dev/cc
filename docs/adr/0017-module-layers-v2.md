# 17. Module layers v2, enforced at configure time

- Status: Accepted
- Date: 2026-12-08
- Supersedes: the layer table in ADR 0003 (its other rules stay in force)

## Context
ADR 0003 defined one-way layering but nothing checked it, and its table was out of date. Seven of today's
sixteen modules (actor, world, anim, rig, scripting, editor, gameplay) were not in it. Several real edges
contradicted it: renderer → physics (both layer 3), gameplay → renderer, and audio reaching core only
transitively through math.

## Decision
The table lives in `cmake/NovaLayers.cmake` and is checked on every configure by `nova_verify_layers()`
(`cmake/NovaLayerCheck.cmake`).

| Layer | Modules | Role |
|-------|---------|------|
| 0 | core | types, log, assert, time, results, files |
| 1 | memory, jobs, platform, math | runtime services |
| 2 | rhi, physics, audio, scripting, rig, anim, actor, editor | CPU-side domain systems and the GPU abstraction; nothing here draws |
| 3 | renderer, world | composition: rendering, the world runtime |
| 4 | gameplay | game framework |

Rules checked:
1. A module links only modules in **strictly lower** layers. PUBLIC, PRIVATE and INTERFACE edges all count,
   and aliases are resolved.
2. **No cycles** in the transitive closure.
3. **Forbidden edges**, checked transitively: core depends on nothing, and actor, world and editor never reach
   renderer, so they stay usable headless. `gameplay → renderer` is a known violation registered as
   `WARN_ONLY` until P1-01 splits out `engine/model`.
4. Every `engine/<m>` target must have a row in the table.
5. **Includes follow links.** `tools/check_module_includes.py` (CI `hygiene` job) rejects
   `#include "nova/…"` of a header owned by a module that is not in the includer's link closure. Header
   ownership comes from where the file lives, because `actor` publishes headers under `nova/gameplay/actor/`.

Physics sits in layer 2, not 3 as in ADR 0003. The renderer consumes simulation state (water, cloth, FLIP)
to draw it, and physics never needs the renderer.

## Escape hatches
- `-DNOVA_LAYERS_WARN_ONLY=ON` downgrades every violation to a warning, for local experiments only. CI keeps
  the default.
- Known header-only exceptions are listed in `KNOWN_EXCEPTIONS` in `tools/check_module_includes.py`, each with
  the roadmap item that removes it. Today that is `editor/thumbnail_cache.hpp`, a renderer-backed header used
  only by the Studio app (P1-12).

## Consequences
- An upward or forbidden link fails configure with the offending edge named. The check itself is tested by
  `cmake.layers_{ok,upward,cycle,forbid}` (`tests/cmake/layers`).
- `nova_tests` still adds `engine/renderer/src` to its include path for `ui_sdf_icons.hpp`. Tests are not a
  module, so the check does not cover this; it goes away when the icon baker gets a public header (P1-12).
