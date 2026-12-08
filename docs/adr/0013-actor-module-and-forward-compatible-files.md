# 13. Actor data module and forward-compatible actor files

- Status: Accepted
- Date: 2026-11-30

## Context
Actor assets (`.nova.actor.json`) were part of `Nova::gameplay`, which links `Nova::renderer`, so the pure data
model pulled in Vulkan and its tests only ran in Vulkan builds. The reader matched substrings line by line: it
broke on re-indented or reordered files, ignored `"version"`, and silently dropped every component it did not
know on the next save. A plugin system cannot exist on top of that: disabling a plugin would erase its data
from every actor that used it.

## Decision
- **Module.** `engine/actor` builds `Nova::actor` (core + math only). Include paths stay
  `nova/gameplay/actor/...` and the namespace stays `nova::gameplay::actor`, so no caller changed.
  `Nova::gameplay` links it publicly. Actor tests run in every build, with or without Vulkan.
- **Reader.** `NOVA_ACTOR` files are parsed with nlohmann/json 3.11.3, pinned and used privately (never in a
  public header, ADR 0003). The app may build without exceptions, so `JSON_NOEXCEPTION` is defined and only the
  non-throwing surface is used: `parse(..., allow_exceptions = false)`, `find()`, an `is_*()` check before every
  `get`, and `dump(..., error_handler_t::replace)`.
- **Compatibility.** The legacy `NOVA_SMART_ACTOR` prefab format is frozen and keeps its original migration
  reader. Input that is not valid JSON also falls back to the original reader. Everything that loaded before
  still loads the same way.
- **Unknown data is data.** Components with an unknown `"comp"` and unknown top-level keys are kept verbatim in
  `ActorAsset::unknown_components` / `unknown_fields` and written back unchanged.
- **Versioning.** `kActorFormatVersion = 2`. The file version is read into `ActorAsset::source_version`.
  Newer files load best-effort and are reported through `ActorLoadReport::newer_than_build`; failures carry
  a reason in `ActorLoadReport::error`.

## Invariants (tests/actor_tests.cpp)
- For every v2 file the JSON reader and the original line reader produce identical assets.
- `serialize(load(serialize(a))) == serialize(a)`, including unknown components and sections.
- Re-indented / reordered files load; corrupted input (3000 mutations) never crashes.
- All shipped legacy prefabs load.

## Consequences
- Plugins can add components that survive being disabled or opened in an older build.
- Unknown *keys inside known components* are still dropped; that needs schema-driven components (Phase 2).
