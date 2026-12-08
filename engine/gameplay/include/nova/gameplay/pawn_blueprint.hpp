#pragma once

// ============================================================================
// NOVA Pawn Blueprint — Simple Visual Node Graph Scripting VM ("برمجة غراف بسيطة")
// Unreal-Blueprint-inspired visual programming built specifically for TPS/FPS Pawns:
//   - 32 High-Level Gameplay, Camera, Movement, Animation & Audio Nodes
//   - Typed Pins (Exec, Bool, Float, Vec3, String, AnimSlot, AudioCue)
//   - Cycle-Safe, Step-Bounded Execution VM with Live Wire Pulse Telemetry
//   - 4 1-Click Starter Templates (FPS Tactical, TPS Action, Hybrid Parkour, Blank)
//   - Zero-Dependency JSON Serialization (.nova.pawn.json)
// ============================================================================

#include "nova/gameplay/pawn_animation.hpp"
#include "nova/gameplay/pawn_controller.hpp"
#include "nova/gameplay/pawn_types.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nova::gameplay {

enum class BpPinType : u8 {
    Exec = 0,
    Bool = 1,
    Float = 2,
    Vec3 = 3,
    String = 4,
    AnimSlot = 5,
    AudioCue = 6,
    Count
};

[[nodiscard]] constexpr const char* to_string(BpPinType t) noexcept {
    switch (t) {
    case BpPinType::Exec:     return "Exec";
    case BpPinType::Bool:     return "Bool";
    case BpPinType::Float:    return "Float";
    case BpPinType::Vec3:     return "Vec3";
    case BpPinType::String:   return "String";
    case BpPinType::AnimSlot: return "Anim";
    case BpPinType::AudioCue: return "Audio";
    default:                  return "Any";
    }
}

enum class BpNodeCategory : u8 {
    Event = 0,
    Flow = 1,
    Camera = 2,
    Movement = 3,
    Animation = 4,
    AudioFx = 5,
    Variable = 6,
    Ui = 7,        // HUD / menu panels (NOVA-WebUI)
    Count
};

[[nodiscard]] constexpr const char* to_string(BpNodeCategory c) noexcept {
    switch (c) {
    case BpNodeCategory::Event:     return "Events";
    case BpNodeCategory::Flow:      return "Flow Control";
    case BpNodeCategory::Camera:    return "Camera & Feel";
    case BpNodeCategory::Movement:  return "Movement & Stats";
    case BpNodeCategory::Animation: return "Animation";
    case BpNodeCategory::AudioFx:   return "Audio & FX";
    case BpNodeCategory::Variable:  return "Variables & Math";
    case BpNodeCategory::Ui:        return "UI & HUD";
    default:                        return "General";
    }
}

enum class BpNodeKind : u8 {
    // Events (0..11)
    EventOnPlayStart = 0,
    EventOnTick = 1,
    EventOnJump = 2,
    EventOnLanded = 3,
    EventOnSprintStart = 4,
    EventOnSprintStop = 5,
    EventOnCrouchToggle = 6,
    EventOnFire = 7,
    EventOnReload = 8,
    EventOnCameraToggle = 9,
    EventOnFootstep = 10,
    EventOnInteract = 11,

    // Flow Control (12..17)
    FlowBranch = 12,
    FlowSequence = 13,
    FlowDoOnce = 14,
    FlowCooldown = 15,
    FlowFlipFlop = 16,
    FlowDelay = 17,

    // Camera & Feel (18..23)
    CamSetPerspective = 18,
    CamTogglePerspective = 19,
    CamSwapShoulder = 20,
    CamSetDistance = 21,
    CamSetFov = 22,
    CamAddShake = 23,

    // Movement & Stats (24..31)
    MoveSetSpeedScale = 24,
    MoveAddImpulse = 25,
    MoveSetGravityScale = 26,
    PawnModifyHealth = 27,
    GetPawnSpeed = 28,
    GetPawnFlag = 29,     // param_int: 0=IsMoving, 1=IsGrounded, 2=IsSprinting, 3=IsCrouching, 4=IsSliding, 5=IsAiming, 6=IsTPS
    MathCompareFloat = 30,// param_int: 0=>, 1=<, 2=>=, 3=<=, 4===
    ToggleFlashlight = 31,

    // Animation (32..36)
    AnimPlaySlot = 32,
    AnimPlayUpperBody = 33,
    AnimCrossfadeState = 34,
    AnimSetPlayRate = 35,
    AnimSetAimWeight = 36,

    // Audio & FX & Variables (37..43)
    AudioPlayCue = 37,
    AudioPlayCustomWav = 38,
    FxMuzzleFlash = 39,
    DebugPrintLog = 40,
    VarSetBool = 41,
    VarGetBool = 42,
    VarSetFloat = 43,
    VarGetFloat = 44,

    // UI & HUD (45..47) - drive NOVA-WebUI HTML panels. Appended: kind ids are saved in .nova.pawn.json.
    UiShowPanel = 45,      // param_str = panel name (data-nova-panel in the HUD html)
    UiHidePanel = 46,      // param_str = panel name
    EventOnUiCommand = 47, // param_str = command; fired by an HTML button with data-nova-cmd="bp:<command>"

    // Locomotion (48..50) - TPS side-camera locomotion control (category Movement)
    LocoSetStrafeMode = 48,  // Bool "Strafe": body faces the camera (strafe clips) or faces where it runs
    LocoSetTurnInPlace = 49, // Bool "Enabled", Float "Threshold" (deg)
    GetLocoDirection = 50,   // Float "Angle" (move dir vs body, deg), Bool "Strafing", Bool "Turning"

    // Weapon / armed locomotion set (51..54)
    EventOnHolster = 51,     // 1 key: draw / holster (category Events)
    AnimSetArmed = 52,       // Bool "Armed": weapon in hand -> armed clip set + its speeds (category Animation)
    AnimToggleArmed = 53,    // draw <-> holster
    GetIsArmed = 54,         // Bool "Armed"

    // Corrective & Assistive Motion (55..56) - secondary motion, 360-deg orientation warp & shooter recoil
    AnimSetMotionAssist = 55, // Bool "Enabled", Float "Strength" (0..2)
    AnimRecoilKick = 56,      // Float "Intensity" (0.1..3.0) - triggers spring recoil on shoulder/spine/arms/head

    // Extended Game UI & HUD (57..59) - World Notifications, Dynamic PNG/JPG Images, 3D World Markers
    UiNotify = 57,            // param_str = "Title | Subtitle | channel", param_float = duration_s
    UiSetImage = 58,          // param_str = "slot_id=path/to/icon.png" (data-nova-img)
    UiWorldMarker = 59,       // param_str = "template | Title", param_float = progress01 (<0 off), param_bool = clamp_edge
    TriggerExplosion = 60,    // param_float = tnt_kg, param_float2 = radius (m), param_str = preset name or index ("0".."7")

    // World signals (61..62) - the player talks to Smart Actors through the actor Event Bus
    SendSignal = 61,          // param_str = signal name: every actor rule "When On Signal <name>" fires (Flow)
    EventOnSignal = 62,       // param_str = signal name: fires when an actor rule targets the Player with Emit Signal

    Count
};

[[nodiscard]] BpNodeCategory blueprint_node_category(BpNodeKind kind) noexcept;

// ---- Type rules -------------------------------------------------------------------------------
// Same type always connects. Bool <-> Float convert automatically (no Cast nodes):
//   Bool -> Float : true = 1, false = 0        Float -> Bool : any non-zero value = true
// Exec never mixes with data: Exec says *when*, data pins say *what value*.
[[nodiscard]] constexpr bool bp_pins_compatible(BpPinType from, BpPinType to) noexcept {
    if (from == to) return true;
    return (from == BpPinType::Bool && to == BpPinType::Float) || (from == BpPinType::Float && to == BpPinType::Bool);
}
[[nodiscard]] constexpr bool bp_pin_converts(BpPinType from, BpPinType to) noexcept {
    return from != to && bp_pins_compatible(from, to);
}

// ---- Validation ("Problems") ------------------------------------------------------------------
enum class BpIssueLevel : u8 { Info = 0, Warning = 1, Error = 2 };
enum class BpIssueFix : u8 { None = 0, DeleteNode = 1, RemoveWire = 2 };

struct BpIssue {
    BpIssueLevel level = BpIssueLevel::Warning;
    u32 node_id = 0;              // node the problem is shown on (0 = whole graph)
    u32 wire_id = 0;              // wire involved, if any
    BpIssueFix fix = BpIssueFix::None;
    std::string message;          // plain language: what is wrong + what to do
};

// A node kind that can be dropped at the end of a dragged wire, and the input pin it plugs into.
struct BpNodeMatch {
    BpNodeKind kind = BpNodeKind::EventOnPlayStart;
    i32 pin = 0;
    bool converts = false;        // true when the wire will convert Bool <-> Float
};
[[nodiscard]] const char* blueprint_node_title(BpNodeKind kind) noexcept;
[[nodiscard]] const char* blueprint_node_subtitle(BpNodeKind kind) noexcept;

struct BpPin {
    std::string name;
    BpPinType type = BpPinType::Exec;
    bool is_output = false;
};

struct BpNode {
    u32 id = 0;
    BpNodeKind kind = BpNodeKind::EventOnPlayStart;
    std::string custom_title; // optional user override
    Vec2 pos{80.0f, 80.0f};
    std::vector<BpPin> inputs;
    std::vector<BpPin> outputs;

    // Inline editable parameters (fast, zero-boilerplate node configuration!)
    f32 param_float = 0.0f;
    f32 param_float2 = 0.0f;
    i32 param_int = 0;
    bool param_bool = false;
    Vec3 param_vec3{0.0f, 5.0f, 0.0f};
    std::string param_str;

    // Runtime visual pulse & flow state (not serialized)
    f32 exec_pulse = 0.0f;      // 1.0 when fired -> decays to 0.0 for glowing graph wires!
    bool do_once_done = false;
    bool flip_flop_b = false;
    f32 cooldown_remaining = 0.0f;
};

struct BpWire {
    u32 id = 0;
    u32 from_node = 0;
    i32 from_pin = 0;   // index into outputs
    u32 to_node = 0;
    i32 to_pin = 0;     // index into inputs
    f32 exec_pulse = 0.0f;
};

struct BpDelayedExec {
    u32 node_id = 0;
    i32 output_pin = 0;
    f32 remaining_sec = 0.0f;
};

enum class PawnPresetTemplate : u8 {
    FpsTacticalShooter = 0,
    TpsActionAdventure = 1,
    HybridStealthParkour = 2,
    BlankStarter = 3,
    TpsSideLocomotion = 4, // ROBOOT TPS locomotion pack: side camera, strafe, turn-in-place, sprint faces run dir
    Count
};

[[nodiscard]] constexpr const char* to_string(PawnPresetTemplate t) noexcept {
    switch (t) {
    case PawnPresetTemplate::FpsTacticalShooter:   return "FPS Tactical Shooter";
    case PawnPresetTemplate::TpsActionAdventure:   return "TPS Action Adventure";
    case PawnPresetTemplate::HybridStealthParkour: return "Hybrid Stealth / Parkour";
    case PawnPresetTemplate::BlankStarter:         return "Blank Event Starter";
    case PawnPresetTemplate::TpsSideLocomotion:    return "TPS Side Cam Locomotion";
    default:                                       return "FPS Tactical";
    }
}

struct BpExecContext {
    PawnMovementConfig* move_cfg = nullptr;
    PawnCameraConfig* cam_cfg = nullptr;
    PawnAudioConfig* audio_cfg = nullptr;
    PawnRuntimeState* state = nullptr;
    CharacterAnimator* animator = nullptr;
    std::vector<PawnAudioEvent>* audio_events = nullptr;
    std::vector<PawnActionEvent>* action_events = nullptr;
    f32 dt = 0.016f;
};

class PawnBlueprintGraph {
public:
    PawnBlueprintGraph();

    void clear();
    u32 add_node(BpNodeKind kind, const Vec2& pos);
    bool remove_node(u32 node_id);
    u32 connect(u32 from_node, i32 from_pin, u32 to_node, i32 to_pin);
    bool disconnect(u32 wire_id);
    void disconnect_pin(u32 node_id, bool is_output, i32 pin_index);

    [[nodiscard]] BpNode* find_node(u32 id) noexcept;
    [[nodiscard]] const BpNode* find_node(u32 id) const noexcept;
    [[nodiscard]] bool can_connect(u32 from_node, i32 from_pin, u32 to_node, i32 to_pin) const noexcept;
    // Plain-language reason a connection is refused ("" when it is allowed).
    [[nodiscard]] std::string why_cannot_connect(u32 from_node, i32 from_pin, u32 to_node, i32 to_pin) const;
    // Every node kind with an input that accepts a wire of `from_type` (exact matches first).
    [[nodiscard]] static std::vector<BpNodeMatch> nodes_accepting(BpPinType from_type);
    // Pins a node of `kind` gets when created (for menus / previews).
    [[nodiscard]] static BpNode make_prototype(BpNodeKind kind);

    // Checks the whole graph: broken / mismatched wires, nodes that can never run, unused values,
    // endless loops, unnamed or never-set variables, missing sound files, wires dropped while loading.
    // Sorted: errors first. Cheap enough to run every frame for editor-sized graphs.
    [[nodiscard]] std::vector<BpIssue> validate() const;
    // Applies an issue's suggested fix (delete node / remove wire). Returns false if nothing changed.
    bool apply_fix(const BpIssue& issue);
    // Wires that from_json() could not restore (missing node or incompatible pins).
    [[nodiscard]] const std::vector<std::string>& load_issues() const noexcept { return load_issues_; }

    // 1-Click Starter Templates (also tunes move_cfg & cam_cfg if provided!)
    void build_preset(PawnPresetTemplate preset, PawnMovementConfig* move_cfg = nullptr,
                      PawnCameraConfig* cam_cfg = nullptr);

    // Resets runtime DoOnce / FlipFlop / Cooldown / DelayedExec / Variables when entering Play Mode.
    void reset_runtime();

    // Ticks delayed execs, cooldowns, wire visual pulses, and dispatches automatic Pawn events + OnTick!
    void tick_and_dispatch(BpExecContext& ctx);

    // Explicitly fires all event nodes of the given kind (e.g. EventOnPlayStart, EventOnJump).
    void trigger_event(BpNodeKind event_kind, BpExecContext& ctx);
    // Fires only the event nodes of `event_kind` whose name (param_str) equals `name` (e.g. On UI Command "OpenGate").
    void trigger_named_event(BpNodeKind event_kind, std::string_view name, BpExecContext& ctx);

    // Variable store
    void set_bool_var(const std::string& name, bool v) { bool_vars_[name] = v; }
    [[nodiscard]] bool get_bool_var(const std::string& name, bool def = false) const;
    void set_float_var(const std::string& name, f32 v) { float_vars_[name] = v; }
    [[nodiscard]] f32 get_float_var(const std::string& name, f32 def = 0.0f) const;
    [[nodiscard]] const std::unordered_map<std::string, bool>& bool_vars() const noexcept { return bool_vars_; }
    [[nodiscard]] const std::unordered_map<std::string, f32>& float_vars() const noexcept { return float_vars_; }

    [[nodiscard]] const std::vector<BpNode>& nodes() const noexcept { return nodes_; }
    [[nodiscard]] std::vector<BpNode>& nodes() noexcept { return nodes_; }
    [[nodiscard]] const std::vector<BpWire>& wires() const noexcept { return wires_; }
    [[nodiscard]] std::vector<BpWire>& wires() noexcept { return wires_; }
    [[nodiscard]] const std::vector<std::string>& debug_log() const noexcept { return debug_log_; }
    void clear_debug_log() { debug_log_.clear(); }

    // Direct JSON fragment serialization (used by PawnSystem .nova.pawn.json save/load)
    [[nodiscard]] std::string to_json() const;
    bool from_json(std::string_view json_text);

    std::string graph_name = "Default_Pawn_BP";
    bool enabled = true;

private:
    static void populate_pins_for_kind(BpNode& n);
    void execute_from_output_pin(u32 node_id, i32 out_pin, BpExecContext& ctx, u32& step_budget);
    void execute_node(BpNode& node, BpExecContext& ctx, u32& step_budget);

    [[nodiscard]] bool eval_bool_from(const BpNode& src, i32 src_pin, const BpExecContext& ctx, int depth) const;
    [[nodiscard]] f32 eval_float_from(const BpNode& src, i32 src_pin, const BpExecContext& ctx, int depth) const;
    [[nodiscard]] bool eval_bool_input(const BpNode& node, i32 in_pin, const BpExecContext& ctx, bool fallback,
                                       int depth = 0) const;
    [[nodiscard]] f32 eval_float_input(const BpNode& node, i32 in_pin, const BpExecContext& ctx, f32 fallback,
                                       int depth = 0) const;
    [[nodiscard]] Vec3 eval_vec3_input(const BpNode& node, i32 in_pin, const BpExecContext& ctx, const Vec3& fallback,
                                       int depth = 0) const;
    [[nodiscard]] std::string eval_string_input(const BpNode& node, i32 in_pin, const BpExecContext& ctx,
                                                const std::string& fallback, int depth = 0) const;

    u32 next_node_id_ = 1;
    u32 next_wire_id_ = 1;
    std::vector<BpNode> nodes_;
    std::vector<BpWire> wires_;
    std::vector<BpDelayedExec> delayed_execs_;
    std::unordered_map<std::string, bool> bool_vars_;
    std::unordered_map<std::string, f32> float_vars_;
    std::vector<std::string> debug_log_;
    std::vector<std::string> load_issues_;
};

} // namespace nova::gameplay
