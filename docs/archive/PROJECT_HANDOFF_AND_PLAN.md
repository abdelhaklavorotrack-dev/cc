> **Archived 2026-12-08.** Historical handoff notes from the source snapshot. Its phase list is superseded by
> [`docs/ROADMAP.md`](../ROADMAP.md); do not update it.

# NOVA-LuminaRT (NOVA PRISM) — Code Handoff & Architecture Plan

## 1. Snapshot Summary
- **Engine:** NOVA-LuminaRT (C++23 / Vulkan 1.3 Hybrid Ray-Traced Renderer + Jolt Physics + Active Ragdoll + Lua 5.4 + Control Rig Pose Editor + Smart AI + NOVA Actor System)
- **Verified Status:**
  - `nova_guerrilla.exe` (MSVC Release `/W4`): Builds & links cleanly (`Exit Code 0`).
  - `nova_tests.exe`: **143 / 143 test cases passed** (**26,169 assertions**), including `actor_tests.cpp`, `ai_pawn_tests.cpp`, `scripting_tests.cpp`, `pose_edit_tests.cpp`, `physics_tests.cpp`.
- **What is in this ZIP:**
  - Full source code (`engine/`, `apps/`, `tests/`, `tools/`, `docs/`, `cmake/`, `.github/`, root CMake/config files).
  - Lightweight JSON/Lua manifests (`assets/Prefabs/`, `assets/Scripts/`, locomotion/pose JSON manifests).
  - Excluded to keep handoff tiny (~1.5 MB): `build/`, `dist/`, `third_party/` (managed via CMake), `.nova_cache/`, `_backup_*`, `.git/`, and ~8.8 GB of binary meshes/textures/HDRIs/audio.

## 2. Key Codebase Map
- `engine/gameplay/include/nova/gameplay/actor/` & `engine/gameplay/src/actor/`:
  - `actor_events.hpp` — Canonical Event & Command vocabulary (`ActorEvent`, `ActorCommand`).
  - `actor_components.hpp` — 12 optional composable components (`Visual`, `Physics`, `Health`, `Motion`, `Interaction`, `Animator`, `Ragdoll`, `Audio`, `VFX`, `UI Widget`, `AI`, `Script`).
  - `actor_graph.hpp/.cpp` — Deterministic Event -> Condition/Delay -> Command graph evaluator.
  - `actor_asset.hpp` & `actor_templates.cpp` — `ActorAsset`, `ActorInstanceOverrides`, and 9 starter templates built purely from components.
  - `actor_io.hpp/.cpp` — Lossless `.nova.actor.json` serializer/deserializer + auto-migration from legacy `.nova.prefab.json`.
- `apps/guerrilla/studio/`:
  - `01_types_prefabs.inl` .. `24_pose_editor.inl` — Modular FrostEd/Unreal-style Studio panels & tools.
  - `25_smart_actors.inl` — Scene bridge: Drag & Drop 3D Ghost Preview, Starter Actors, Play Mode runtime (Doors, Explosive Barrels + Chain Reaction, Cover Vault, Turret Scan + Wireless AI Alarm, Keypads, Trigger Zones, Enemy Guards, Medkit, Elevator), Lua Event Bridge, Dual-Target Event Wiring + Signal Delay.
  - `26_actor_studio.inl` — Unified **NOVA Actor Studio** floating/Chrome-Tab window (opened via Double-Click in Content Browser or `Open in Actor Studio...` in Inspector), showing dynamic tabs ONLY for components present on the Actor.
- `tests/actor_tests.cpp` — Unit tests for templates, Event Graph delays/one-shots, Instance Overrides, `.nova.actor.json` round-trip, and legacy prefab migration.

## 3. Progress Against Approved Roadmap
- **Phase A (DONE):** Clean `engine/gameplay/actor/` data model, Event Bus contract, Graph engine, `.nova.actor.json` IO + legacy migration, AssetVfs support, and unit tests.
- **Phase B (DONE):** Unified `NOVA Actor Studio` window (`26_actor_studio.inl`) wired to Double-Click & Inspector, dynamic component-driven tabs, `Save & Sync Scene`, and clean context-aware Scene Inspector.
- **Phase C.1 (DONE, 2026-12-05):** Authored Actor Studio graphs run in Play. An actor with a `.nova.actor.json` (or the sidecar next to a legacy prefab) is *graph-driven*: the graph decides (OnSpawn / OnInteract / OnEnter / OnExit / OnSpotted / OnDamaged / OnDeath / OnPickup / OnMoveStart / OnMoveEnd), built-in components execute (Open, Close, Toggle, Lock, Unlock, SetVisible, Damage, Heal, PlaySound, PlayFX + the wiring commands). Actors without an authored graph keep the built-in role logic unchanged. Authored rules and Inspector wiring share one ActorRuntime instance (`nova::world::make_play_asset`). Not yet executed: PlayClip, SetAnimParam, Ragdoll, widgets, SwapMesh, Impulse, StopSound.
- **Phase C.2 (DONE, 2026-12-05):** The 7 starter roles with decisions (Door, Keypad, Trigger Zone, Turret, Barrel, Medkit, Elevator) run their template graph in Play even without a sidecar file; a sidecar / .nova.actor.json overrides it. Templates hand "fire now" to the Inspector wiring via `EmitSignal nova.wire` (`gameplay::actor::kInspectorWiringSignal`) instead of hard-coding one action. Turning off *Window > Actor Graph Wiring (Beta)* restores the fully built-in logic.
- **Phase C.3 (DONE, 2026-12-05):** All 9 starter roles are graph-driven. Tactical Cover gets OnDamaged/OnDeath FX rules; Enemy Guard spawns its pawn from `OnSpawn -> SpawnAI` (new command, ambush-held guards still wait for their trigger); Barrel and Turret fire their Inspector wiring from `OnDeath -> EmitSignal nova.wire` (the built-in detonation dispatch is skipped for graph-driven actors). C++ for graph-driven actors now only runs components: motion, turret sweep/detection, pickup hover/respawn, vault, damage/health, detonation physics.
- **Phase C.4 (DONE, 2026-12-05):** The Actor Studio *Graph* tab is a real node canvas (`apps/guerrilla/studio/26b_actor_graph_canvas.inl`). One Event node per trigger (derived, not stored) wires to one Command node per rule; Command node positions are the rule's `nx`/`ny` in `.nova.actor.json`. RMB pan, wheel zoom around the cursor, drag nodes (an Event node drags its whole group), double-click or `+ Add Rule` to add, drag from an Event pin to empty canvas to create a rule or onto a Command node to re-trigger it, drag a Command input pin onto another Event to move it. Right panel edits When / Do / Target / Delay / Value / Arg / Tag / Once per Play, Duplicate, Delete (or Del over the canvas). Delay shows as a badge on the wire; commands Play does not run yet are marked "Preview only". The simulator strip pulses the wires that fire. Older files whose nodes overlap are laid out once on open (`ActorGraph::auto_layout`, not recorded as an edit). Engine: `find_rule`, `auto_layout`, `has_overlapping_nodes`, `triggers_in_use` + 2 tests in `actor_tests.cpp`.
- **Phase D.1 (DONE, 2026-12-05):** Audio slots are real. `PlaySound(slot)` plays the slot's `.wav` (path relative to the project's Assets folder) as a 3D voice with the slot's volume/pitch; a built-in key such as `boom_tnt`, a missing slot or an unreadable file keeps the built-in synth sound (one toast per bad file). Slots named `loop` / `*_loop` loop; `StopSound(slot)` (empty = all) now runs; all actor voices stop when Play ends. Actor Studio > Audio / FX edits slots (name, Choose .wav..., Volume, Pitch, Preview, add/remove) in `26c_actor_studio_audio.inl`. Engine: `find_audio_slot`, `is_audio_file_path`, `audio_slot_loops` (`actor_components.hpp`) + test. Only PCM WAV is decoded (no .ogg yet); voices do not follow a moving actor.
- **Phase D.2 (DONE, 2026-12-05):** VFX slots are real. Each slot names a built-in preset (`crack_burst`, `tnt_plume`, `debris_burst`, `ground_slam`, `dust_puff`; `debris` is an alias) and a scale; `PlayFX(slot)` spawns it at the actor in Play (`play_actor_vfx_slot` / `emit_actor_vfx_preset`, 25_smart_actors.inl). No slot or an unknown preset keeps the old built-in effect for that tag; `tnt_plume` is skipped when Detonate already made the plume. Actor Studio > Audio / FX edits VFX slots (name, preset buttons, Scale, Preview at the view target, add/remove) in `26c_actor_studio_audio.inl`; Houdini FX now keep animating in the paused editor so Preview plays out. Engine: `VfxPreset`, `kVfxPresetNames`, `vfx_preset_from_name`, `find_vfx_slot` + test. Presets are code, not authored particle assets.
- **Phase D.3 (DONE, 2026-12-05):** The UI Widget component drives the Play HUD for graph-driven actors: [E] prompt, HP bar (once damaged), alert badge (while alerted) and a world label, each starting from the authored component. `ShowWidget` / `HideWidget` (arg `hp`, `prompt`, `alert`, `label`, aliases `health`/`interact`/`badge`/`text`; empty = all; unknown name toasts) and `SetUiText` (new label, empty hides it) now run in Play (`actor_widget_state`, 25_smart_actors.inl); actors without the component keep the built-in HUD rules. Actor Studio > UI Widget gains a World Label field. Engine: `ActorWidget`, `actor_widget_from_name`, `ActorWidgetState` + test.
- **Phase D: DONE.**
- **Phase C.5 (DONE, 2026-12-05):** Rule conditions: Event -> Condition -> Delay -> Command. `ActorGraphRule::condition` / `condition_value` (`ActorCondition`: Value > / <, Health < / >= %, Is Open / Closed, Is Locked / Unlocked, Chance %), saved as `"cond"` / `"cv"` only when set. `ActorGraphRuntime::on_event` takes an optional `ActorStateSnapshot`; a failed condition skips the rule without using up its one-shot; Chance uses a per-session xorshift (reset re-seeds, deterministic). `last_fired_rules()` reports which rules fired. `ActorRuntime::set_state_query` feeds live health / open / locked in Play (25_smart_actors.inl, ensure_wiring_bridge). Canvas: gate badge on the wire + "If ..." row on the node, If picker + Percent/Threshold slider in the rule panel; SIMULATE strip gets HP / Open / Locked / Value inputs (shown when a rule has a condition) and pulses only rules that fired. Tests: actor (names, evaluation, one-shot, chance, save/load) + world (state query).
- **Phase C.6 (DONE, 2026-12-05):** Level Wiring window (`26d_level_wiring.inl`, floating window id 14, Window menu "Level Wiring"): every Smart Actor and Point Light is a node placed like a top-down map of the level (then separated so none overlap; Map Layout rebuilds, nodes can be dragged, positions are view-only). Drag a sender's green pin onto a node to set Target #1 (or #2; a third wire replaces #2), picking the likely action on the first wire. Click a wire to edit Action / Delay / One-Shot (shared by the sender), Test Signal, Remove (or Del); click a node to select the actor (Pick in 3D, Wire Nearest, Clear, Test). Data model unchanged (`link_target_guid`, `link_target_guid_2`, `link_action`, `signal_delay_sec`, `trigger_one_shot`), so saved scenes and the bus/legacy runtimes are untouched. The Inspector Event Wiring drawer now only summarises (#1 / #2, action, delay) with "Edit in Level Wiring" and "Test Signal".
- **Phase E.1 (DONE, 2026-12-05):** Player <-> actors. Rules get a fourth target, **Player** (`target_slot` 3 -> `kPlayerActorGuid`, `actor_events.hpp`); Studio runs those commands on the pawn (`execute_player_command`, 25_smart_actors.inl): Damage (death ragdoll at 0 HP), Heal, Impulse (push away from the sender, m/s), PlaySound (pawn cue name: hurt, jump, land, fire, reload, melee, interact... using the pawn's own .wav), PlayFX (VFX preset name), Emit Signal (fires the pawn Blueprint **On Signal <name>** node via `PawnSystem::queue_signal`). Every Play frame the player's events are broadcast to all running actor graphs as OnSignal tags `player.jump / land / fire / reload / interact / hurt (value = damage) / death / respawn` (`ActorRuntime::broadcast`, `broadcast_player_signals`). New pawn Blueprint nodes: **Send Signal to World** (61, actor rules "On Signal <name>" fire, value pin) and **On Signal** (62). Tests: actor (Target Player + save/load), world (broadcast + player-addressed commands), gameplay (Send Signal / On Signal).
- **Phase E.2 (DONE, 2026-12-05):** PlayClip / StartRagdoll / RecoverRagdoll / Impulse / SwapMesh run in Play (only SetAnimParam stays "Preview only"). AI pawns remember the Smart Actor that spawned them (`AiNpc::owner_guid`, `ai_spawn_at(..., owner_guid)`), so an Enemy Guard's rules drive its pawns: **PlayClip <slot>** (`anim_slot_from_name`: case / spaces / `_` ignored, e.g. `melee`, `custom_1`; any other name = anim state), **StartRagdoll** = alive knock-down (`ai_knock_down`: muscles from the Ragdoll component, pistol kept, brain paused; gets up after Value seconds, else the component's Recover After, 0 = until **RecoverRagdoll**, `ai_recover_knockdown` snaps up where the hips landed, health kept). **Impulse** (Value = m/s, default 6, away from the sender, slightly up): Dynamic physics bodies, Enemy Guard pawns (ragdoll chest when down), and the Player. **SwapMesh <tag>** shows another built-in mesh (`kSwapMeshTags`: crate, slab, boulder, sphere, smart_* ...); collider unchanged; Stop restores. PlayClip also works with Target Player. Test: `anim_slot_from_name`.
- **Phase E.3 (DONE, 2026-12-05):** Actor Studio's Animator tab is now **Character** (`draw_actor_character_tab`, 26c_actor_studio_audio.inl): pick the character the actor spawns as (a `.nova.pawn.json` selected in the Content Browser, or Default = TPS locomotion guard; written to the AI component's `pawn_asset`, which Save & Sync puts on the scene instance, and mirrored in `AnimatorComponent::manifest_path`), Armed toggle, Open Pawn Studio, and **Load Clip List** (reads the character's bound unarmed + armed slots via `ai_ensure_template`); clicking a clip sets it on the Play Clip rule selected in the Graph tab. Pawn Studio itself (player character, animations, Blueprint, sounds) stays a separate window for now; moving its panels into Actor Studio is the remaining E step.
- **Phase F.1 (DONE, 2026-12-05):** Level variables and timers, run by `nova::world::ActorRuntime` itself (engine-side, tested). Commands **SetVar / AddVar** (Arg = name, Value = number; unset names read 0; every change broadcasts **OnVarChanged** to all actors, tag = name, value = new value), **StartTimer / StopTimer** (Arg = timer name, Value = seconds, rule flag `timer_repeat` saved as `"rep"`; fires **OnTimer** with tag = name on the target; restarting resets it; StopTimer with empty name stops all of the target's timers). Conditions **Var > / Var < / Var =** read `condition_var` (saved `"cvar"`) through `ActorStateSnapshot::vars`. Variables and timers reset at Play start / stop (`reset_all`, `clear`). HUD html can show them: `data-nova-text="var.keys"` / `data-nova-bar="var.keys"` (`level_var_ui_text`). Graph tab: Var field + Compare slider for Var conditions, Set to / Add (-100..100), Seconds + Repeat for timers, contextual Arg placeholders. Not yet: the Actor Studio simulator has no variables (Var conditions read 0 there).
- **Phase F.2 (DONE, 2026-12-05):** Second rule condition: `condition2` / `condition2_value` / `condition2_var` joined to the first by AND or OR (`condition_or`), saved as `"cond2"`, `"cv2"`, `"cvar2"`, `"cor"`; both are evaluated by `test_condition`, text via `actor_rule_condition_text`. Graph tab: "If 2" button (picker 5) under the first condition, AND/OR toggle, Var 2 / value inputs; choosing "Always" for the first condition clears the second. New commands: **Teleport** (target goes to the position of the actor named in Arg, empty Arg = the sender; Dynamic bodies via `set_body_transform(..., reset_velocity)`; Player: feet + velocity reset), **Destroy** (hidden, collider off, body destroyed, graph despawned with its timers, sounds stopped; later commands to it are dropped via `destroyed_actor_guids_`; Stop restores it), **SpawnActor** (Arg = name of an actor to copy, placed at the target; queued in `pending_actor_spawns_` and made after the bus dispatch in `pump_wiring_bus`; new guid, name `<name>_N`, fresh health/state, own Jolt body through `create_entity_body` (split out of `rebuild_rigid_body_world`), its Actor Graph started via `start_actor_graph` and OnSpawn raised; max 256 per Play; terrain / cloth / water / pawn / poly-mesh / grid-box actors are refused). Not yet: spawned copies have no buoyancy or fracture; Destroy does not remove guards the actor already spawned.
- **Phase F.3 (DONE, 2026-12-05):** **Gamepad** (engine `nova::platform`, tested): SDL3 opens the first pad (`SDL_INIT_GAMEPAD`, hot-plug, falls back to another on unplug); `Input` keeps buttons / sticks / triggers (triggers also act as buttons, 0.55 / 0.35 hysteresis); `PadMapping` (button -> key or mouse button, look speed, radial deadzone, invert Y) is applied with `apply_pad_mapping(map, enabled)` each frame, so mapped buttons report as their key / mouse button and every keyboard-driven system (pawn, Blueprint key events, Lua `nova.is_key_down`) runs from the pad; enabled only in Play while the game has the controls. Defaults: A Space, B C, X R, Y E, LB Q, RB 1, L3 LeftShift, R3 V, Start F8 (also closes the game menu), LT Mouse Right, RT Mouse Left. Left stick = analog move, right stick = look (900 px/s x look speed). Names: `key_name` / `pad_button_name` / `pad_bind_name` (+ parsers); text format `pad_mapping_to_text` / `pad_mapping_from_text`, saved to `nova_gamepad.cfg` in the working folder. Pawn Studio tab 5 **Controls**: per-button rebinding (click, then press a key / mouse button; Esc cancels, Backspace clears), live stick / trigger view, Look Speed, Deadzone, Invert Y, Reset. Lua reads pad buttons as `"Pad A"`, `"Pad RT"`... **Lua in the graph:** command **RunLua** (Arg `fn` or `fn:text`, calls `fn(self, text or Value)` in the target's own script, clear toasts for no script / no function / Lua error); Lua `nova.signal(actor, tag [, value])` and `nova.broadcast(tag [, value])` raise On Signal in running graphs (`ScriptHostCallbacks::actor_signal`); numeric Lua vars and level vars mirror each other (`ActorRuntime::set_var_listener`, guarded by `var_bridge_busy_`). Not yet: tested in the app; one pad at a time; no rumble; pad cannot drive editor UI or the HTML game menu.
- **Phase G.1 (DONE, 2026-12-05):** **Guard brain authoring.** `AiBrainSettings` (engine `nova::gameplay::actor`, inside `AiComponent::brain`): perception (vision range, FOV, hearing, reaction, memory), combat (health, damage / shot, fire range, spread), patrol mode **Wander / Path / Stand** (radius, wait at point, loop or back-and-forth, up to 32 points stored as offsets from the guard), **Flee** (on/off, health fraction). Saved in `.nova.actor.json` (keys `vis fov hear react bhp dmg frng acc srch mem pmode prad pwait ploop pts flee fleehp`, both readers), in the level (`smart_aib`, one-line `ai_brain_to_text`) and in prefabs (`aib`); old files keep the defaults. Brain (`AiPawnBrain`): new state **Flee** (appended to `AiState`; runs away re-planning every 0.8 s, never shoots, searches once out of sight and past `flee_distance`), `AiPatrolStyle` Path (walks `patrol_points`, resumes from the closest after a search) and Stand (returns to its post, scans around its facing); `alert_to` no longer cancels a flight. Studio: `ai_spawn_at` copies the owner Enemy Guard's brain into the pawn's `AiConfig` (`ai_apply_brain_settings`, points ground-snapped; preferred range kept inside fire range); **AI events into the owner's graph** (`ai_report_state_change`): OnStateEnter (tag = state name, value = distance to player), OnSpotted (tag `player`), OnAlert (tag `noise`), OnDeath (tag `pawn`), OnDamaged (tag `body` / `head` / `melee`, value = damage). Actor Studio > AI & Tactical shows the brain for guard actors (`26e_actor_guard_brain.inl`). Inspector > Enemy Guard: Wander / Path / Stand, **Draw Patrol Path** (viewport: click the ground to add numbered points, Backspace removes the last, Enter / Esc finishes; the selected guard's path is always drawn), Clear Path. Tests: actor IO round trip (JSON + line reader), brain text, flee, path order (loop and back-and-forth), standing guard. Not yet: tested in the app; points are not rotated with the guard; one brain per Enemy Guard (all its pawns share it); melee guards also flee but have no special melee tuning in the panel.
- **Phase H.1 (DONE, 2026-12-05):** **Game flow core.** Engine `nova::world::GameFlow` (`game_flow.hpp/.cpp`, unit-tested): states **Playing / Paused / Won / Lost** (the first Win / Lose decides; `frozen()` while paused or ended), `GameRules` (lives, 0 = unlimited; respawn delay; keep level variables between levels), checkpoint (name, position, yaw; cleared on a new level), lives (`player_died` -> Respawn or GameOver "Out of lives"; Retry refills), play clock (runs only while Playing), deaths, and the save format `Saves/<slot>.nova.game.json` (`format: NOVA_GAME_SAVE`, level, checkpoint, player pos / yaw / health, lives, play time, vars, destroyed actor guids; nlohmann without exceptions; `sanitize_save_slot`, `format_play_time`). New graph commands (appended to `ActorCommand`): **SetCheckpoint** (arg = marker actor, empty = sender), **LoadLevel** (scene name / path), **WinGame**, **LoseGame** (arg = end-screen message), **SaveGame**, **LoadGame** (arg = slot); green in the command picker. Studio host `26f_game_flow.inl`: real **pause** - the loop's gameplay `dt` is 0 while frozen (`game_sim_dt`; physics, AI, pawn, actors, Lua and the play clock stop; menus and HTML UI use `frame_dt`), game input blocked like an open HTML menu; built-in **Pause / Victory / Game Over** menu (`draw_game_flow_overlay`) in the exported game and in editor Play (fullscreen or inside the viewport): Resume, Back to Checkpoint, Save / Load (slot `quick`), Restart Level, Retry from Checkpoint / Play Again, Quit / Stop. ESC: exported game and fullscreen Play open the pause menu (F5 still stops editor Play). Deaths cost a life; respawn after the level's delay at the last checkpoint (fresh spawn), else the old get-up in place; out of lives -> Game Over (the body keeps falling behind it). **LoadLevel in editor Play keeps the edited scene**: on the first switch the Play-start snapshot (entities + sky) is written to `Saved/PlayOrigin/play_origin.nscene` and loaded back on Stop with the original path and dirty flag (the other level's file is never written); variables carry over when the rule says so. Lua `load_scene` now goes through the same path. Load Game reloads (or switches to) the saved level, spawns the player at the saved spot, then restores variables, removed actors, health, lives, checkpoint and clock once the level's graphs run. HTML commands: `pause`, `resume`, `toggle_pause`, `save_game:<slot>`, `load_game:<slot>`, `restart_level`, `retry`, `checkpoint`, `load_level:<scene>`; HUD text `game.lives / time / state / checkpoint / deaths / level / message`, bars `game.lives01`. Rules saved with the level settings (`gf_lives gf_respawn gf_keep_vars`), edited in Level Wiring's side panel (GAME RULES). Tests: 6 world tests (states, lives, checkpoints, save round trip, bad files, slots / time). Not yet: tested in the app; audio keeps playing while paused; no save-slot browser (H.2); menu / pause / HUD templates come in H.2.
- **Phase H.2 (DONE, 2026-12-05):** **Menus, save slots, HTML game menus.** Engine: `GameSave::saved_unix` (`saved_at` in the file), `GameSaveInfo` + `list_game_saves(dir)` (every readable `*.nova.game.json`, newest first; other files skipped; tested), `GameRules::autosave_at_checkpoint` (level key `gf_autosave`); `WebUiRuntime::has_panel` and `hud_interactive` (a HUD takes clicks on its open panels; ESC stays with the game; scrim drawn in the HUD region). Studio: built-in menu pages **Save Game** (Slot 1-3 with level | play time | local date) and **Load Game** (all saves, newest first, max 6); a new checkpoint writes the `auto` slot; **Continue** (newest save) and **New Game** (fresh play-through from the Play-start scene, variables not carried); a loaded save never gets carried variables; "Main Menu" button in exported games that have an HTML menu; **game sounds pause** (the audio thread skips mixing while Paused, voices resume in place; UI click sounds are silent while paused too); the game holds still behind any HTML menu over Play (exported game's main menu, F8). **HTML game menus:** a HUD panel named `pause`, `victory` or `gameover` is opened by the engine for that state and replaces the built-in menu (`sync_game_flow_html_panels`). New HTML commands `new_game`, `continue`, `main_menu`, `quit_game` (exported game: close; editor Play: Stop); `play` resumes a paused game. Text bindings `save.<slot>`, `save.latest`, `save.count`. Templates `assets/ui/nova_game_menu.html` (New Game, Continue + latest save, Load panel with autosave / 3 slots, Settings, Quit) and `assets/ui/nova_game_hud.html` (health, lives, time, checkpoint, toasts + pause / victory / gameover panels); not baked here (needs Edge): Game UI Studio > pick the file > Re-Bake. Game UI Studio's AI prompt lists the new bindings. Not yet: tested in the app; templates never baked/viewed; no delete-save; the exported game picks its menu / HUD in Export (phase J).
- **Joint Limits (DONE, 2026-12-05):** **Kinematic pose limits with Jolt (angle limits only).** Fixes animated characters folding their arms into the chest, hyperextended elbows / knees, owl heads. Engine `nova::physics` `pose_limits.hpp/.cpp` (built with Jolt): every joint of the 16-part humanoid (same parts and parents as the Active Ragdoll) is turned into a Jolt constraint-space rotation and clamped by `JPH::SwingTwistConstraintPart::ClampSwingTwist` (pyramid swing + twist) - the limit math of `SwingTwistConstraint`, with no bodies, simulation or motors. Hinges (elbow, knee, ankle) are swing-twist joints whose twist axis is the bone and whose one free swing axis is the hinge, so flexion and pronation do not fight. Human range of motion (the ragdoll limits are tighter on purpose and would stiffen running / idle): spine 40 fwd / 25 back / 25 side per joint, neck 60 / 55 / 40, turn 75; shoulder cone centred straight out (T- and A-pose rigs alike): raise 120, lower 100 (arm at the side is 90; more goes into the ribs), across the chest 125, back 60, rotation 95; elbow -8..150, pronation 90, side play 15; wrist 75 / 80 / 40; hip centred down: flex 125, extend 35, adduct 35, abduct 55, rotate 45; knee -5..145 (never forward); ankle -25..50. Right side is mirrored. A clamped parent carries its children (forward kinematics); `strength` blends (0..1); joints whose bones are missing are skipped. `CharacterAnimator`: `joint_limits_enabled` (default ON) / `joint_limits_strength`, applied after clips, aim, recoil, secondary motion, weapon grip and the get-up blend, before Foot IK (also in Pawn Studio scrubbing); only the bones whose own joint was out of range are rewritten; stats `joint_limits_clamped()` / `joint_limits_max_violation_deg()`. Saved in the pawn file (`joint_limits_enabled`, `joint_limits_strength`); Pawn Studio has "Joint Limits (Jolt)" ON/OFF, Limit Strength, and a live "Clamped N joints" line. Tests: `nova_pose_limits_jolt_tests` (30 checks incl. 2000 random poses that all end inside the limits, Jolt asserts on) and a doctest on a Mixamo-style rig (elbow 50 -> 8, forward knee 37 -> 2, arm in the chest stopped at the side). Not yet: tested in the app on the real characters; limits are one table for every humanoid (no per-pawn editor). **Arm Spread** (same pass, before the limits): both upper arms rotate outward in the frontal plane by `arm_spread_deg` (default 12, 0..35) so idle arms do not hang against the hips; `arm_spread_move` (0.35) of it while moving, none while aiming down sights, smoothed; saved in the pawn file; Pawn Studio sliders "Arm Spread (idle)" / "Arm Spread while moving"; doctest: +20 deg outward, 0 while aiming.
- **Phase I.1 (DONE, 2026-12-05): .ogg audio + mixer buses + music.** Engine `nova::audio` `audio_file.hpp/.cpp`: WAV (PCM 8/16/24/32-bit, float 32/64, WAVE_FORMAT_EXTENSIBLE, unknown chunks skipped) and OGG Vorbis (`ogg_vorbis.cpp`, stb_vorbis, built when `nova_stb` exists: `NOVA_AUDIO_HAS_VORBIS`) decode to normalized mono / stereo clips; surround folds down to stereo. `SpatialAudioWorld` buses Effects / Music / Voice / Ambient / Interface (`AudioSource::bus`): lock-free volume, mute, pause (paused voices hold and fade back in), per-bus peak meters, `stop_bus`. Actor audio slots accept .ogg and carry a bus (`"bus"` in the actor file, empty = Effects; Actor Studio slot card has a bus row). New graph commands **PlayMusic** (file, empty = the level's music; crossfade arg) / **StopMusic** (fade arg). Lua `nova.play_music(path [, fade])`, `nova.stop_music([fade])`, `nova.set_volume(bus, v)`, `nova.get_volume(bus)` (bus `master` too). Studio `26g_audio_mix.inl`: music player (looping, equal-power crossfades, Music bus), per-level music + volume (Game Rules panel in Level Wiring; saved as `level_music` / `level_music_vol`; Play starts it, Load Level crossfades), player mixer Master + 5 buses with mutes and live meters, kept in `<Assets>/Saves/audio_settings.json`. Pause now pauses only Effects / Voice / Ambient, so music and menu clicks go on under the pause menu (the H.2 "skip mixing" is gone). Every Studio loader (`load_wav_clip`, import, content browser, file dialogs) takes .ogg. HTML: `music:<file>`, `stop_music`, `volume:<bus>:<v>`, `mute:<bus>`, `unmute:<bus>`, sliders `data-nova-bind="audio.master|sfx|music|voice|ambient|ui"`, toggles `audio.<bus>_muted`, text `audio.<bus>` ("73%") and `audio.track`; `nova_game_menu.html` Settings has Master / Music / Effects. Tests: decoders (WAV variants, mono / 5.1 / round trip / rejects, two OGG fixtures), buses, actor bus round trip + PlayMusic / StopMusic names, Lua hooks. Not yet: streaming decode (a track is decoded whole on first play; cached), music ducking, a Voice dialogue system.
- **NextGen perf (2026-12-05):** NextGen traced every viewport pixel with DLSS-RR at Native 1:1 (`ngr.trace` 55-59 ms at 1440p in Play on an RTX 4070 Ti). DLSS-RR now also upscales: paths are traced at `NextGenDebug::rr_quality` of the viewport (0 Native, 1 Quality 0.667, 2 Balanced 0.58 = default, 3 Performance 0.5, 4 Ultra 0.333; `MVLowRes`, jitter phases 8 / scale^2) and Ray Reconstruction writes the full-size output. Studio: Render tab NextGen > DLSS-RR row "Native / Quality / Balanced / Perf / Ultra" (`render_controls.nextgen_rr_quality`, saved as `ng_rr_quality`). Reference and SVGF stay native.
- **Phase C: DONE.**
- **Phase C (previous plan):** Drive Play Mode execution directly from `ActorGraph` rules (replacing ad-hoc role switches & legacy wiring), upgrade the `Graph` tab into a true visual node canvas (reusing `PawnBlueprintGraph` canvas patterns).
- **Phase D (NEXT):** Wire `AudioComponent` slots (real `.wav/.ogg` playback via `audio_world_`), `VfxComponent` presets, and `UiWidgetComponent` world-space/HUD bindings.
- **Phase E (NEXT):** Wire `AnimatorComponent` & `RagdollComponent` live inside `Actor Studio` and gradually unify `Pawn Studio` into `Actor Studio` so Player, AI Guards, Doors, and Props share one single Actor pipeline.
- **Roadmap to a complete engine (approved goal, 2026-12-05).** Already present and to be built on, not rewritten: Pawn System (glTF/FBX import, skinning, locomotion/armed packs, anim graph, melee, ragdoll, footsteps), NavMesh + AI pawn, terrain, Lua scripting, standalone game export (`game_manifest.hpp`).
  - **Phase E: Player = Actor.** Pawn events (Jump, Land, Attack, Hit, Death, EnterZone, Interact) published on the EventBus so actor rules and Level Wiring react to the player; per-character audio slots (jump/attack/hurt/death) and VFX slots; PlayClip / SetAnimParam / Ragdoll / Impulse / SwapMesh run in Play; Pawn Studio folds into Actor Studio as components.
  - **Phase F: Game logic.** Level/global variables (Set/Add/Compare), AND/OR conditions, timers and repeating events, Spawn/Destroy actor, Teleport, Lua node in the graph, gamepad input mapping.
  - **Phase G: AI authoring.** Behavior component (Patrol / Chase / Search / Flee states) on top of NavMesh + `ai_pawn`, perception settings, patrol paths drawn in the level, AI events into the graph.
  - **Phase H: Game flow & UI.** Main menu / pause / HUD editor, level switching, checkpoints and Save/Load of game state, game-over / win conditions.
  - **Phase I: Content & polish.** .ogg audio + mixer buses, authored particle assets (beyond code presets), cameras / cutscene sequencer, localization tables.
  - **Phase J: Ship.** Export a complete sample game end-to-end, performance budgets (LOD / occlusion / streaming), crash reporting, docs and templates.

---

# NOVA Actor: هيكلية موحّدة

> [!IMPORTANT]
> **المبدأ الأساسي:** الـ Actor هو **حاوية مكوّنات (Components) + مخطط أحداث (Event Graph)**. أي ميزة (Animator، Sound، UI، Ragdoll، AI...) هي **مكوّن اختياري** له تبويب خاص داخل استوديو واحد. لا نضيف نوعاً جديداً، ولا شاشة جديدة، ولا Inspector أطول.

---

## 1. شكل الأصل (Asset)

```mermaid
flowchart LR
    A["NOVA Actor Asset<br/>.nova.actor.json"] --> I["Identity<br/>Name / Tag / Icon / Category"]
    A --> C["Components<br/>(قائمة اختيارية)"]
    A --> V["Variables<br/>(Exposed = قابلة للتعديل في المشهد)"]
    A --> G["Event Graph<br/>(أو Lua بنفس الـ API)"]
    C --> C1[Visual / Parts]
    C --> C2[Physics + Collision]
    C --> C3[Health + Damage]
    C --> C4[Motion]
    C --> C5[Interaction / Trigger]
    C --> C6[Animator]
    C --> C7[Ragdoll]
    C --> C8[Audio]
    C --> C9[VFX]
    C --> C10[UI Widget]
    C --> C11[AI]
```

**النسخة في المشهد** لا تحفظ إلا: `actor_path` + `Transform` + **ما تم تعديله فقط (Overrides)** من الـ Variables المكشوفة. هكذا يبقى الأصل مصدر الحقيقة الوحيد.

---

## 2. فهرس المكوّنات (ثابت ومغلق، والتوسّع يكون بإضافة مكوّن لا نوع)

| المكوّن | ماذا يحمل | **الأحداث التي يطلقها** | **الأوامر التي يقبلها** |
|---|---|---|---|
| **Visual** | أجزاء `.glb` / Mesh + Materials + Lights + Sockets | — | `SetVisible`, `SwapMesh` |
| **Physics** | Static / Dynamic / Kinematic، شكل Collider، كتلة | `OnHit`, `OnSleep` | `Impulse`, `SetBodyType` |
| **Health** | HP، دروع، مراحل تلف، Explosive، Fracture | `OnDamaged`, `OnDeath` | `Damage`, `Heal`, `Detonate` |
| **Motion** | Hinge / Slide / Lift / Spin / Path + سرعة | `OnMoveStart`, `OnMoveEnd` | `Open`, `Close`, `Toggle`, `GoTo` |
| **Interaction** | `[E]` Prompt، Trigger Zone، Pickup | `OnInteract`, `OnEnter`, `OnExit`, `OnPickup` | `Enable`, `Lock`, `Unlock` |
| **Animator** | Skeleton + Clips + State Machine (نعيد استخدام `CharacterAnimator`) | `OnAnimNotify(name)`, `OnStateEnter` | `PlayClip`, `SetParam`, `SetState` |
| **Ragdoll** | ملف مفاصل `ActiveRagdoll` + قوة العضلات | `OnRagdollStart`, `OnGetUp` | `StartRagdoll`, `Recover` |
| **Audio** | خانات صوت مسمّاة (`open`, `hit`, `explode`, `loop`) | `OnSoundEnd` | `PlaySound(slot)`, `StopSound` |
| **VFX** | خانات مؤثرات (`sparks`, `fire`, `smoke`, `blast`) | — | `PlayFX(slot)` |
| **UI Widget** | World-space (HP Bar، `[E]` Prompt، Badge) أو HUD Panel | `OnUiButton(id)` | `ShowWidget`, `HideWidget`, `SetText` |
| **AI** | Brain (Patrol/Combat) **أو** Markup فقط (Cover / Vault / Sensor) | `OnSpotted`, `OnAlert` | `Alert`, `SetTarget` |
| **Script** | Lua بنفس أسماء الأحداث والأوامر أعلاه | (كل الأحداث) | (كل الأوامر) |

> [!NOTE]
> **ناقل الأحداث (Event Bus) هو العقد الوحيد بين الأجزاء.** المكوّنات لا تعرف بعضها البعض، فهي تطلق أحداثاً وتنفّذ أوامر فقط. الـ Graph والـ Lua والـ Event Wiring بين الـ Actors **كلها تستخدم نفس الأسماء**. هذا ما يمنع الضياع عند التوسّع.

---

## 3. ماذا يحدث عند النقر المزدوج: **Actor Studio**

نافذة واحدة. **التبويبات تظهر فقط إن كان المكوّن موجوداً** (برميل ليس له تبويب Animator، وحارس له كل التبويبات).

| التبويب | المحتوى | نعيد استخدام |
|---|---|---|
| **Overview** | شجرة المكوّنات + `+ Add Component` + الـ Variables المكشوفة | لوحة الـ Inspector الحالية |
| **Graph** | عُقد: **Event → (Condition / Delay) → Action** | Canvas الخاص بـ `PawnBlueprintGraph` |
| **Animator** | الـ Clips، الـ State Machine، الـ Notifies، الـ Sockets | Pawn Studio + Pose Editor |
| **Physics** | Collider، كتلة، **ملف Ragdoll (مفاصل وحدود)** | Fracture + `ActiveRagdoll` |
| **Audio / FX** | ربط الخانات بملفات + معاينة | `audio_world_` + Explosion FX |
| **UI** | تصميم الـ Widget وربطه بـ Variable (مثلاً HP ← Bar) | `hud_ui` panels |
| **Preview** | مسرح معزول + أزرار: `Fire Event ▸ OnInteract / OnDamaged / OnDeath` | Viewport الحالي |

**يمين الاستوديو دائماً:** `Save` · `Save & Sync All Instances` · `Revert`.

### توزيع المسؤوليات بين الواجهات

| المكان | ماذا يعرض |
|---|---|
| **Scene Inspector** | `Transform` + الـ Variables المكشوفة (3-6 حقول) + زر **`Open in Actor Studio`**. **لا شيء آخر.** |
| **Actor Studio** | كل التركيب، والمنطق، والأنيميشن، والصوت، والواجهة، والـ Ragdoll |
| **Content Browser** | `Drag` = وضع نسخة · `Double-Click` = Studio · `Right-Click` = أوامر سريعة |

---

## 4. مثالان على نفس الهيكلية

````carousel
**Explosive Barrel**: يحمل 4 مكوّنات فقط
- Visual: `barrel.glb`
- Physics: Dynamic، 34 kg
- Health: 45 HP، Explosive 5.5 kg TNT
- Audio: `hit`, `explode`

Graph:
`OnDamaged → PlaySound(hit)`
`OnDeath → Detonate → PlayFX(blast) → PlaySound(explode)`
<!-- slide -->
**Enemy Guard**: نفس الهيكلية مع مكوّنات أكثر
- Visual + Animator (TPS pack) + Ragdoll
- Health 100 HP، AI Brain، Audio، UI (HP Bar)

Graph:
`OnDamaged → SetParam(flinch) → PlaySound(pain)`
`OnDeath → StartRagdoll → HideWidget(hp)`
`OnSpotted → Alert(radius 30)`
````

> [!TIP]
> **الـ Pawn الحالي يصبح Actor** (Animator + Movement + Camera + Input). على المدى البعيد يندمج **Pawn Studio** داخل **Actor Studio**، فلا يبقى لدينا نظامان متوازيان.

---

## 5. بنية الكود (لكي لا يتضخم ملف `.inl` واحد)

```
engine/gameplay/include/nova/gameplay/actor/
    actor_asset.hpp        // Identity + Components + Variables + Graph (بيانات فقط)
    actor_components.hpp   // structs المكوّنات الـ 12
    actor_events.hpp       // enum الأحداث + الأوامر (العقد الموحّد)
    actor_graph.hpp        // عقد Event→Condition→Action + تنفيذ
    actor_runtime.hpp      // ترتيب التحديث الثابت + Event Bus
    actor_io.hpp           // .nova.actor.json load/save + Overrides
engine/gameplay/src/actor/*.cpp
apps/guerrilla/studio/
    25_smart_actors.inl    → يصبح جسراً رفيعاً (Spawn / Render / Picking)
    26_actor_studio.inl    // واجهة الاستوديو والتبويبات
tests/actor_tests.cpp      // IO round-trip، Graph، Overrides، Event Bus
```

**ترتيب التحديث الثابت في كل Frame:**
`Input/Interaction → AI → Graph/Lua → Motion → Animator → Physics → Ragdoll → Health → Audio/VFX → UI`

---

## 6. خطة الانتقال (بدون كسر ما يعمل اليوم)

| المرحلة | العمل | النتيجة |
|---|---|---|
| **A** | نقل `SmartActorData` إلى `actor_asset.hpp` + Event Bus + الـ IO، وتحويل الـ 9 Starters إلى Templates من المكوّنات | نفس السلوك الحالي على أساس نظيف + Unit Tests |
| **B** | **Actor Studio** (Overview + Preview + Save & Sync)، والـ Double-Click يفتحه، والـ Inspector يُختصر | انتهاء مشكلة الحشو نهائياً |
| **C** | تبويب **Graph** (Event → Action) واستبدال الـ Event Wiring الحالي به | منطق بصري بلا كود |
| **D** | **Audio / FX / UI Widget** كمكوّنات | برميل وباب بأصوات وواجهات حقيقية |
| **E** | **Animator + Ragdoll** كمكوّنات، ودمج الحارس والـ Pawn | Actor بشري كامل من نفس النظام |

> [!WARNING]
> ملفات `.nova.prefab.json` الحالية تُقرأ تلقائياً وتُحوَّل إلى `.nova.actor.json` في المرحلة A، فلن يضيع أي عمل.

## 7. المرحلة 0: سدّ ثغرات سلامة البيانات (منجزة)

- **Prefab + Sidecar:** لا يكتب Actor Studio أبداً فوق `X.nova.prefab.json`. التعديلات تُحفظ في `X.nova.actor.json` بجانبه، والـ Spawn يأخذ الشكل من الـ prefab ثم يطبّق الـ sidecar (`spawn_smart_actor_from_file` في `25_smart_actors.inl`). الـ Apply يحدّث الملفين معاً.
- **عزل Play:** Save / Save & Sync / Spawn Copy / Apply / Save as Smart Actor مرفوضة أثناء Play (`actor_asset_writes_allowed`).
- **Undo:** `gameplay_fields_differ` (`01_types_prefabs.inl`) يغطي حقول Physics / Script / Smart Actor في `chrono_state_changed`، والـ Inspector يسجّل تعديلات هذه الأقسام كخطوة undo مدمجة. Save & Sync و Apply و Spawn Copy قابلة للتراجع.
- **ActorGraph:** حالة التشغيل في `ActorGraphRuntime`، ولا تنتقل مع نسخ الـ asset. معرّفات القواعد فريدة دائماً (`normalize_rule_ids` عند التحميل).
- **كتابة ذرّية:** `nova/core/fs_atomic.hpp` تُستخدم في `.nscene` والـ actors والـ prefabs والمواد وملف المشروع.
- **Lua:** حذف `load` و `string.dump`، وسقف ذاكرة للـ VM (`ScriptEngine::set_memory_limit`، الافتراضي 256 MB).

## 8. المرحلة 1: أساسات النواة (منجزة)

- **وحدة `Nova::actor` مستقلة** (`engine/actor`): تعتمد على core و math فقط، بلا renderer أو Vulkan. مسارات الـ include والـ namespace لم تتغير.
- **قارئ JSON حقيقي** لملفات `.nova.actor.json` (nlohmann 3.11.3، بلا exceptions). يقبل أي تنسيق أو ترتيب مفاتيح، ويقرأ رقم الإصدار، ويعطي سبب الفشل.
- **لا فقدان للبيانات المجهولة:** المكوّنات والأقسام غير المعروفة تُحفظ كما هي وتُكتب عند الحفظ. هذا شرط أساسي لنظام الإضافات.
- **توافق كامل:** ملفات `.nova.prefab.json` القديمة تبقى على قارئها الأصلي، وأي ملف غير صالح كـ JSON يرجع للقارئ القديم.
- **إصلاحات:** بناء الاختبارات بلا Vulkan كان مكسوراً (`thumbnail_lru.hpp` و `thumbnail_preview_tests.cpp`)، و `PhysicsWorld::create_joint` كان يقفل جسمين بقفلين منفصلين (assert في Debug وتجمّد محتمل في Release)، أصبح `BodyLockMultiWrite`.
- التفاصيل: `docs/adr/0013-actor-module-and-forward-compatible-files.md`.

## 9. المرحلة 2 (جانب المحرك): نواة World (منجزة)

- **وحدة `Nova::world`** (`engine/world`) بلا renderer: `EventBus` و `ComponentRegistry` و `ActorRuntime`.
- **Event Bus مؤجَّل:** لا dispatch متداخل، موجات بحد أقصى، اشتراكات آمنة أثناء التنفيذ، وإزالة كل ما سجّلته إضافة بنداء واحد.
- **سجل المكوّنات:** المكوّنات الـ 12 مسجّلة مع حقولها ووحداتها، و `nova.*` محجوز للمحرك. هذا ما ستبني عليه الإضافات والـ Inspector المولَّد.
- **تشغيل الـ ActorGraph فعلياً:** الأحداث تدخل كـ `nova.event.*` والأوامر تخرج كـ `nova.cmd.*`، والإشارات بين الـ actors تمر عبر الـ bus.
- **المرحلة 2b (منجزة، اختيارية):** Window > Actor Graph Wiring (Beta). عند تفعيلها تمر الإشارات بين الـ actors (Keypad → باب، Trigger → كمين، برميل → برميل) عبر الـ bus بدل الاستدعاء المتداخل. مطفأة افتراضياً؛ حركة الأبواب والمصعد والكاميرات لم تتغير. التفاصيل: `docs/adr/0014-world-core-event-bus-registry.md`.

## 10. المرحلة 3: عزل Play وسلامة Undo (منجزة)

- **عزل Play كامل:** عند Stop تعود السماء والإضاءة (حتى لو غيّرها Lua أو F9) والتحديد وربط Actor Studio، لا الكيانات فقط.
- **لا Undo أثناء Play:** `push_undo` و Ctrl+Z والـ timeline معطّلة في Play، فلا تدخل حالة اللعب في سجل المحرر. آخر تعديل يُثبَّت قبل بدء Play.
- **التحديد بالمعرّف الثابت:** حذف كائن لا ينقل التحديد إلى كائن آخر (`remap_entity_refs` + `nova/editor/guid_remap.hpp`).
- **Undo داخل Actor Studio:** Ctrl+Z / Ctrl+Y بعد النقر داخل Actor Studio تتراجع عن تعديلات الأصل نفسه. يعتمد على مقارنة القيمة (`nova/editor/snapshot_history.hpp`) فيغطي كل الحقول والمكوّنات المستقبلية دون كود لكل حقل؛ سحب الـ slider خطوة واحدة.
- **المتبقي لاحقاً:** استبدال لقطات المشهد الكاملة (`chrono_nodes_`) بأوامر لكل خاصية، وتحويل كل المراجع إلى guid؛ يتم مع تفكيك Studio (المرحلة 5).
