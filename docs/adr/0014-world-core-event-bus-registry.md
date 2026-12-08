# 14. World core: event bus, component registry, data-driven actor runtime

- Status: Accepted (engine side). Studio wiring is the next step (Phase 2b).
- Date: 2026-11-30

## Context
Actor behaviour in Studio is hand-written per role (`step_smart_actors`, `execute_smart_signal_on_target` in
`apps/guerrilla/studio/25_smart_actors.inl`). Signals dispatch recursively and immediately (only `chain_depth`
guards it) and hold `entities[...]` references across calls that can grow the vector. `ActorGraph` exists but
never runs in Play. Adding a component touches ~10 places in 8+ files, and nothing exists that a plugin could
register into.

## Decision
New module `engine/world` (`Nova::world`, depends on core, math, actor; no renderer):
- **`TypeKey`**: 64-bit FNV-1a of a namespaced name. `PersistentId` = `CraftEntity::guid`. `PluginId` 0 = core.
- **`EventBus`**: deferred publish, FIFO waves, at most `max_waves` per `dispatch()` (leftovers stay queued),
  bounded queue, subscribe/unsubscribe safe inside handlers, `unsubscribe_owner(plugin)`.
- **`ComponentRegistry`**: name, file tag, owner, schema version and field schema per component type;
  `nova.*` reserved for core; duplicates rejected; `unregister_owner` + `epoch()` for cache invalidation;
  sorted `list()`. The 12 built-in actor components are registered with file tags that match the actor files.
- **`ActorRuntime`**: runs `ActorGraph` rules on the bus. Input `nova.event.<Name>` addressed to an actor,
  output `nova.cmd.<Name>` for systems to execute. `EmitSignal` becomes `nova.event.OnSignal` on the wired
  target, so chains are deferred and bounded. Assets are `shared_ptr<const ActorAsset>`; per-instance state is
  an `ActorGraphRuntime`; instances are keyed by `PersistentId` in an ordered map.

## Invariants (tests/world_tests.cpp, also run under ASan/UBSan)
- No handler runs inside `publish()`; handler-published events land in the next wave.
- An endless signal loop costs at most `max_waves` per dispatch and never recurses.
- Despawning a wired target mid-chain is safe; its commands are simply not produced.
- Same inputs give a byte-identical event/command trace.
- Every component tag the actor writer emits is registered.

## Phase 2b (done): Event Wiring on the bus, opt-in
- Studio owns `world_bus_` + `actor_runtime_` (`09_private_state.inl`). Switch: Window > Actor Graph Wiring
  (Beta), off by default, persisted in `studio-layout.ini` (`feature.actor_graph_wiring`).
- When on (Play only), `dispatch_smart_signal` no longer executes targets directly. The sender's Inspector
  wiring becomes rules via `make_wire_asset` (trigger: OnSignal tag `nova.wire`), the runtime handles the delay,
  and `execute_wire_command` runs each command by guid through the existing `execute_smart_signal_on_target`.
  Chains (barrel -> barrel) become bus waves instead of recursion.
- Continuous role behaviour (door/elevator motion, turret sweep, medkit, interaction prompt) is unchanged;
  it moves to component systems in Phase 4.
- Play start/stop and toggling the switch clear the runtime and pending events.

## Follow-ups
- Run authored Actor Studio graphs (not only wiring) once role behaviour is component systems (Phase 4).
- Generate Inspector / Actor Studio component UI from `ComponentRegistry` field schemas.
- Make the switch the default after side-by-side comparison in real scenes, then delete the legacy path.
