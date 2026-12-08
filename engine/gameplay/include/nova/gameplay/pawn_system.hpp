#pragma once

// ============================================================================
// NOVA Gameplay Engine — Unified PawnSystem Facade + .nova.pawn.json Asset I/O
// Single entry point combining:
//   - PawnMovementConfig, PawnCameraConfig, PawnAudioConfig
//   - PawnController (TPS/FPS physics + spring-arm camera + collision sweep)
//   - CharacterAnimator (GLB character + external GLB anim retargeter + skinning)
//   - PawnBlueprintGraph (Visual Node Graph VM + 1-click presets)
//   - Complete .nova.pawn.json Save / Load
// ============================================================================

#include "nova/gameplay/pawn_animation.hpp"
#include "nova/gameplay/pawn_blueprint.hpp"
#include "nova/gameplay/pawn_controller.hpp"
#include "nova/gameplay/pawn_types.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace nova::gameplay {

class PawnSystem {
public:
    PawnSystem();

    // Applies a 1-click starter template (updates movement, camera & visual blueprint graph together!).
    void apply_preset(PawnPresetTemplate preset);

    // Resets runtime state & blueprint VM and spawns at `feet_pos` facing `yaw_rad`.
    void begin_play(const Vec3& feet_pos, f32 yaw_rad);

    // Advances the entire TPS/FPS Pawn for one frame:
    //   1. PawnController physics, stance, stamina, collisions & spring-arm camera
    //   2. PawnBlueprintGraph event dispatch & visual wire pulse VM
    //   3. CharacterAnimator state machine, crossfades, sockets & footstep notifies
    void tick(f32 dt, const PawnInputState& input, const PawnWorldQuery& world);

    // Advances only the character animator in Editor Preview mode (no physics displacement).
    void tick_editor_preview(f32 dt, AnimSlot preview_slot = AnimSlot::Count);

    // Ticks the live Visual Animation State Machine & 2D BlendSpace Pad in Editor mode.
    void tick_anim_graph_pad(f32 dt, f32 pad_x, f32 pad_y, bool grounded, bool sprinting,
                             bool crouching, bool sliding, bool aiming);

    // Evaluates live skinned vertices for rendering into WorldRenderer::update_vertices().
    bool evaluate_character_skinning(std::vector<std::vector<renderer::Vertex>>& out_prim_vertices) const;

    // Saves & loads complete Pawn Asset (.nova.pawn.json): character GLB, external anim GLBs,
    // slot bindings, movement/camera/audio configs, sockets, and Blueprint Graph!
    bool save_pawn_asset(const std::filesystem::path& path, const std::filesystem::path& assets_root = {}) const;
    bool load_pawn_asset(const std::filesystem::path& path, const std::filesystem::path& assets_root = {},
                         std::string* out_error = nullptr);
    // Hot reload: re-reads ONLY the "blueprint" section of a .nova.pawn.json (character, animations and configs
    // stay untouched). If the file is unreadable or half-written the current graph is kept and false is returned.
    bool reload_blueprint_from_file(const std::filesystem::path& path, std::string* out_error = nullptr);

    // ---- Locomotion packs ------------------------------------------------------------------------
    // Loads a pack described by a manifest (e.g. assets/Animations/TPS_Locomotion/tps_locomotion_manifest.json):
    // the character .glb with its embedded clips, each clip bound to its AnimSlot by "role", clip speeds
    // (cadence matches the real move speed), and the recommended TPS side camera + strafe / turn-in-place
    // settings. No Blueprint wiring. Returns false (and the reason) if the manifest or character fails.
    bool load_locomotion_pack(const std::filesystem::path& manifest_path, std::string* out_error = nullptr);
    // Smart-Retargets all locomotion + armed clips from a manifest onto the CURRENTLY loaded character
    // (without replacing the character's mesh!). Fixes any newly imported T-Pose character in 1 click!
    bool retarget_locomotion_pack(const std::filesystem::path& manifest_path, std::string* out_error = nullptr);
    // Armed (weapon) locomotion pack for the loaded character, e.g. Pistol_Locomotion/pistol_manifest.json:
    // FBX / glTF clips by role into the animator's armed set, their capture speeds, and the weapon model.
    // A locomotion manifest can name one with "armed_pack": it is then loaded with it.
    bool load_armed_pack(const std::filesystem::path& manifest_path, std::string* out_error = nullptr);
    // Draw (true) / holster (false) the weapon: swaps to the armed clip set and its walk / run speeds.
    void set_armed(bool armed);
    [[nodiscard]] bool is_armed() const noexcept { return animator.is_armed(); }
    // Walk / run / strafe / backwards speeds = capture speeds of the clips in the active set (unarmed or armed),
    // sprint at least 25% above run. Called after loading a pack and on every draw / holster.
    void apply_clip_speeds();
    // World-space hit (bullet / blow): physical muscle reaction on the character + a stagger push of the body
    // for heavy torso / leg hits. strength: 1 = pistol round (see CharacterAnimator::apply_hit_reaction).
    HumanoidBone apply_hit(const Vec3& world_point, const Vec3& world_dir, f32 strength);
    std::string armed_pack_path;    // manifest of the loaded armed pack (generic path)
    // Pose Editor file of the loaded pack (corrections + weapon grip), auto-loaded with the pack
    std::string pose_file_path;
    bool save_pose_file(std::string* out_error = nullptr) const;
    bool load_pose_file(std::string* out_error = nullptr);
    std::string weapon_model_path;  // weapon mesh drawn on the "WeaponR" / "HolsterR" sockets ("" = none)
    Vec3 weapon_muzzle_local{0.0f, 0.073f, 0.168f}; // muzzle in weapon space (NOVA_Pistol.glb), flash + light origin
    f32 armed_walk_speed = 0.0f;    // clip capture speeds of the armed set (0 = keep the unarmed speed)
    f32 armed_run_speed = 0.0f;
    // True when this character pack binds a melee attack clip (e.g. ASHFALL Warden / Soldier / Warlord / Naga)
    // and has no firearm armed_pack -> enables Third-Person Melee Action controls & hides FPS rifle viewmodel!
    [[nodiscard]] bool has_melee_combat() const noexcept {
        return !animator.has_armed_set() &&
               animator.slot_bindings()[static_cast<usize>(AnimSlot::Melee)].clip_index >= 0;
    }

    // ---- HUD / menu bridge (NOVA-WebUI) --------------------------------------------------------
    // An HTML button with data-nova-cmd="bp:OpenGate" queues "OpenGate"; the next tick() fires every
    // "On UI Command" node named OpenGate (queued so its actions land in that tick's event lists).
    void queue_ui_command(std::string_view name) { ui_command_queue_.emplace_back(name); }
    // A Smart Actor rule targeting the Player with Emit Signal <name>: the next tick() fires every
    // "On Signal" node named <name>.
    void queue_signal(std::string_view name) { signal_queue_.emplace_back(name); }
    // Text for data-nova-text ids:  pawn.health  pawn.max_health  pawn.stamina  pawn.speed  pawn.view
    //                                bp.<Variable>  (Set Float / Set Bool variables of the Blueprint)
    // Returns false when the id is unknown.
    bool ui_text(std::string_view id, std::string& out) const;
    // Number for data-nova-bar ids: pawn.health01 pawn.stamina01 pawn.speed01 (0..1), pawn.health,
    // pawn.stamina, pawn.speed (raw) and bp.<Variable> (raw; give the bar min / max in the html).
    bool ui_value(std::string_view id, f32& out) const;

    // Consume events emitted during the latest `tick()`
    [[nodiscard]] const std::vector<PawnAudioEvent>& audio_events() const noexcept { return audio_events_; }
    [[nodiscard]] const std::vector<PawnActionEvent>& action_events() const noexcept { return action_events_; }
    [[nodiscard]] const std::vector<FiredAnimNotify>& anim_notifies() const noexcept { return anim_notifies_; }
    void clear_events() {
        audio_events_.clear();
        action_events_.clear();
        anim_notifies_.clear();
    }

    // Public components for direct inspector / studio binding
    std::string pawn_name = "Hero_Pawn";
    std::string asset_path;
    PawnMovementConfig movement{};
    PawnCameraConfig camera{};
    PawnAudioConfig audio{};
    PawnRuntimeState state{};
    PawnController controller{};
    CharacterAnimator animator{};
    PawnBlueprintGraph blueprint{};

private:
    std::vector<PawnAudioEvent> audio_events_;
    std::vector<PawnActionEvent> action_events_;
    std::vector<FiredAnimNotify> anim_notifies_;
    std::vector<std::string> ui_command_queue_;
    std::vector<std::string> signal_queue_;
    bool play_started_ = false;
    // Movement speeds follow the active clip set (feet must not slide after drawing the weapon).
    bool armed_speeds_applied_ = false;
    void sync_armed_movement();
};

} // namespace nova::gameplay
