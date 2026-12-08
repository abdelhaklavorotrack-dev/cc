#include "nova/gameplay/pawn_blueprint.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace nova::gameplay {

namespace {

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(c);
    }
    return out;
}

// Lightweight zero-dependency JSON field readers for blueprint & pawn serialization
bool find_key_pos(std::string_view obj, std::string_view key, usize& out_val_pos) {
    const std::string pat = "\"" + std::string(key) + "\"";
    usize p = 0;
    while ((p = obj.find(pat, p)) != std::string_view::npos) {
        p += pat.size();
        while (p < obj.size() && std::isspace(static_cast<unsigned char>(obj[p]))) ++p;
        if (p < obj.size() && obj[p] == ':') {
            ++p;
            while (p < obj.size() && std::isspace(static_cast<unsigned char>(obj[p]))) ++p;
            out_val_pos = p;
            return true;
        }
    }
    return false;
}

bool read_json_string(std::string_view obj, std::string_view key, std::string& out) {
    usize p = 0;
    if (!find_key_pos(obj, key, p) || p >= obj.size() || obj[p] != '"') return false;
    ++p;
    out.clear();
    while (p < obj.size()) {
        char c = obj[p++];
        if (c == '\\' && p < obj.size()) {
            char n = obj[p++];
            if (n == 'n') out.push_back('\n');
            else if (n == 't') out.push_back('\t');
            else out.push_back(n);
        } else if (c == '"') {
            return true;
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool read_json_float(std::string_view obj, std::string_view key, f32& out) {
    usize p = 0;
    if (!find_key_pos(obj, key, p) || p >= obj.size()) return false;
    const char* start = obj.data() + p;
    char* end = nullptr;
    const f32 v = std::strtof(start, &end);
    if (end == start) return false;
    out = v;
    return true;
}

bool read_json_int(std::string_view obj, std::string_view key, i32& out) {
    usize p = 0;
    if (!find_key_pos(obj, key, p) || p >= obj.size()) return false;
    const char* start = obj.data() + p;
    char* end = nullptr;
    const long v = std::strtol(start, &end, 10);
    if (end == start) return false;
    out = static_cast<i32>(v);
    return true;
}

bool read_json_bool(std::string_view obj, std::string_view key, bool& out) {
    usize p = 0;
    if (!find_key_pos(obj, key, p) || p >= obj.size()) return false;
    if (obj.substr(p, 4) == "true") { out = true; return true; }
    if (obj.substr(p, 5) == "false") { out = false; return true; }
    return false;
}

bool extract_bracket_block(std::string_view text, usize open_pos, char open_ch, char close_ch, std::string_view& out) {
    if (open_pos >= text.size() || text[open_pos] != open_ch) return false;
    int depth = 0;
    bool in_str = false;
    for (usize i = open_pos; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"' && (i == 0 || text[i - 1] != '\\')) {
            in_str = !in_str;
            continue;
        }
        if (in_str) continue;
        if (c == open_ch) ++depth;
        else if (c == close_ch) {
            --depth;
            if (depth == 0) {
                out = text.substr(open_pos, i - open_pos + 1);
                return true;
            }
        }
    }
    return false;
}

} // namespace

// ============================================================================
// Node Metadata (Categories, Titles, Subtitles)
// ============================================================================

BpNodeCategory blueprint_node_category(BpNodeKind kind) noexcept {
    const u8 k = static_cast<u8>(kind);
    if (kind == BpNodeKind::EventOnUiCommand || kind == BpNodeKind::EventOnHolster ||
        kind == BpNodeKind::EventOnSignal)                     return BpNodeCategory::Event;
    if (kind == BpNodeKind::SendSignal)                        return BpNodeCategory::Flow;
    if (kind == BpNodeKind::AnimSetArmed || kind == BpNodeKind::AnimToggleArmed ||
        kind == BpNodeKind::GetIsArmed || kind == BpNodeKind::AnimSetMotionAssist ||
        kind == BpNodeKind::AnimRecoilKick)                      return BpNodeCategory::Animation;
    if (kind == BpNodeKind::LocoSetStrafeMode || kind == BpNodeKind::LocoSetTurnInPlace ||
        kind == BpNodeKind::GetLocoDirection)                  return BpNodeCategory::Movement;
    if (kind == BpNodeKind::TriggerExplosion)                  return BpNodeCategory::AudioFx;
    if (k >= static_cast<u8>(BpNodeKind::UiShowPanel))         return BpNodeCategory::Ui;
    if (k <= static_cast<u8>(BpNodeKind::EventOnInteract))    return BpNodeCategory::Event;
    if (k <= static_cast<u8>(BpNodeKind::FlowDelay))          return BpNodeCategory::Flow;
    if (k <= static_cast<u8>(BpNodeKind::CamAddShake))        return BpNodeCategory::Camera;
    if (k <= static_cast<u8>(BpNodeKind::ToggleFlashlight))   return BpNodeCategory::Movement;
    if (k <= static_cast<u8>(BpNodeKind::AnimSetAimWeight))   return BpNodeCategory::Animation;
    if (k <= static_cast<u8>(BpNodeKind::DebugPrintLog))      return BpNodeCategory::AudioFx;
    return BpNodeCategory::Variable;
}

const char* blueprint_node_title(BpNodeKind kind) noexcept {
    switch (kind) {
    case BpNodeKind::EventOnPlayStart:     return "On Play Start";
    case BpNodeKind::EventOnTick:          return "On Tick (Frame)";
    case BpNodeKind::EventOnJump:          return "On Jump";
    case BpNodeKind::EventOnLanded:        return "On Landed";
    case BpNodeKind::EventOnSprintStart:   return "On Sprint Start";
    case BpNodeKind::EventOnSprintStop:    return "On Sprint Stop";
    case BpNodeKind::EventOnCrouchToggle:  return "On Crouch Toggle";
    case BpNodeKind::EventOnFire:          return "On Fire Pressed";
    case BpNodeKind::EventOnReload:        return "On Reload Pressed";
    case BpNodeKind::EventOnCameraToggle:  return "On Camera Toggle (V)";
    case BpNodeKind::EventOnFootstep:      return "On Footstep";
    case BpNodeKind::EventOnInteract:      return "On Interact (E)";

    case BpNodeKind::FlowBranch:           return "Branch (If / Else)";
    case BpNodeKind::FlowSequence:         return "Sequence (Then 0-2)";
    case BpNodeKind::FlowDoOnce:           return "Do Once";
    case BpNodeKind::FlowCooldown:         return "Cooldown Gate";
    case BpNodeKind::FlowFlipFlop:         return "Flip Flop (A / B)";
    case BpNodeKind::FlowDelay:            return "Delay (Seconds)";

    case BpNodeKind::CamSetPerspective:    return "Set Camera Mode";
    case BpNodeKind::CamTogglePerspective: return "Toggle FPS / TPS";
    case BpNodeKind::CamSwapShoulder:      return "Swap TPS Shoulder";
    case BpNodeKind::CamSetDistance:       return "Set TPS Arm Dist";
    case BpNodeKind::CamSetFov:            return "Set Camera FOV";
    case BpNodeKind::CamAddShake:          return "Add Camera Shake";

    case BpNodeKind::MoveSetSpeedScale:    return "Set Move Speed Scale";
    case BpNodeKind::MoveAddImpulse:       return "Add Jump / Impulse";
    case BpNodeKind::MoveSetGravityScale:  return "Set Gravity Scale";
    case BpNodeKind::PawnModifyHealth:     return "Modify Health";
    case BpNodeKind::GetPawnSpeed:         return "Get Pawn Speed";
    case BpNodeKind::GetPawnFlag:          return "Get Pawn State Flag";
    case BpNodeKind::MathCompareFloat:     return "Compare Float";
    case BpNodeKind::ToggleFlashlight:     return "Toggle Flashlight";

    case BpNodeKind::AnimPlaySlot:         return "Play Anim Slot";
    case BpNodeKind::AnimPlayUpperBody:    return "Play Upper-Body Anim";
    case BpNodeKind::AnimCrossfadeState:   return "Crossfade Anim State";
    case BpNodeKind::AnimSetPlayRate:      return "Set Anim Play Rate";
    case BpNodeKind::AnimSetAimWeight:     return "Set Aim-Offset Weight";

    case BpNodeKind::AudioPlayCue:         return "Play Pawn Sound Cue";
    case BpNodeKind::AudioPlayCustomWav:   return "Play Custom WAV";
    case BpNodeKind::FxMuzzleFlash:        return "Trigger Muzzle / Shot FX";
    case BpNodeKind::DebugPrintLog:        return "Print Blueprint Log";

    case BpNodeKind::VarSetBool:           return "Set Bool Variable";
    case BpNodeKind::VarGetBool:           return "Get Bool Variable";
    case BpNodeKind::VarSetFloat:          return "Set Float Variable";
    case BpNodeKind::VarGetFloat:          return "Get Float Variable";
    case BpNodeKind::UiShowPanel:          return "Show UI Panel";
    case BpNodeKind::UiHidePanel:          return "Hide UI Panel";
    case BpNodeKind::EventOnUiCommand:     return "On UI Command";
    case BpNodeKind::LocoSetStrafeMode:    return "Set Strafe Mode";
    case BpNodeKind::LocoSetTurnInPlace:   return "Set Turn In Place";
    case BpNodeKind::GetLocoDirection:     return "Get Move Direction";
    case BpNodeKind::EventOnHolster:       return "On Draw / Holster (1)";
    case BpNodeKind::AnimSetArmed:         return "Set Armed";
    case BpNodeKind::AnimToggleArmed:      return "Toggle Armed";
    case BpNodeKind::GetIsArmed:           return "Is Armed";
    case BpNodeKind::AnimSetMotionAssist:  return "Set Motion Assist";
    case BpNodeKind::AnimRecoilKick:       return "Trigger Recoil Kick";
    case BpNodeKind::UiNotify:             return "Push World Notification";
    case BpNodeKind::UiSetImage:           return "Set UI Image (PNG/JPG)";
    case BpNodeKind::UiWorldMarker:        return "Pin 3D World Marker";
    case BpNodeKind::TriggerExplosion:     return "Trigger 3D Explosion";
    case BpNodeKind::SendSignal:           return "Send Signal to World";
    case BpNodeKind::EventOnSignal:        return "On Signal";
    default:                               return "Node";
    }
}

const char* blueprint_node_subtitle(BpNodeKind kind) noexcept {
    switch (kind) {
    case BpNodeKind::EventOnPlayStart:     return "Fires once when Play Mode starts";
    case BpNodeKind::EventOnTick:          return "Fires every frame with Delta Time";
    case BpNodeKind::EventOnJump:          return "Fires when Pawn leaves ground via Jump";
    case BpNodeKind::EventOnLanded:        return "Fires on touchdown with impact speed";
    case BpNodeKind::EventOnFire:          return "Fires on LMB weapon trigger";
    case BpNodeKind::EventOnFootstep:      return "Fires on synchronized stride contact";
    case BpNodeKind::FlowBranch:           return "Routes Exec to True or False";
    case BpNodeKind::FlowCooldown:         return "Blocks re-trigger for N seconds";
    case BpNodeKind::CamSetPerspective:    return "Switches FPS / TPS Over-R / Over-L";
    case BpNodeKind::CamAddShake:          return "Adds camera trauma impulse (0..1)";
    case BpNodeKind::AnimPlayUpperBody:    return "Plays Shoot/Reload over moving legs";
    case BpNodeKind::AudioPlayCue:         return "Emits 3D spatial sound at Pawn";
    case BpNodeKind::UiShowPanel:          return "Shows a HUD panel (data-nova-panel)";
    case BpNodeKind::UiHidePanel:          return "Hides a HUD panel";
    case BpNodeKind::EventOnUiCommand:     return "HTML button data-nova-cmd=\"bp:Name\"";
    case BpNodeKind::VarSetFloat:          return "HUD shows it as data-nova-text=\"bp.Name\"";
    case BpNodeKind::LocoSetStrafeMode:    return "ON: face camera + strafe clips | OFF: face run dir";
    case BpNodeKind::LocoSetTurnInPlace:   return "Feet stay planted; Turn 90/180 clips turn the body";
    case BpNodeKind::GetLocoDirection:     return "Angle 0 fwd, +90 right, -90 left, 180 back";
    case BpNodeKind::EventOnHolster:       return "Fires when the 1 key is pressed";
    case BpNodeKind::AnimSetArmed:         return "ON: pistol in hand + armed clips | OFF: holstered";
    case BpNodeKind::AnimToggleArmed:      return "Draws or holsters the weapon";
    case BpNodeKind::GetIsArmed:           return "True while the weapon is in hand";
    case BpNodeKind::AnimSetMotionAssist:  return "Corrective lean, 360-deg warp, breath & recoil";
    case BpNodeKind::AnimRecoilKick:       return "Fires spring recoil on shoulders, torso & arms";
    case BpNodeKind::UiNotify:             return "Pushes toast/killfeed (Title | Subtitle | channel)";
    case BpNodeKind::UiSetImage:           return "Swaps dynamic PNG/JPG slot (slot_id=path.png)";
    case BpNodeKind::UiWorldMarker:        return "Projects 3D HTML marker (template | Title)";
    case BpNodeKind::TriggerExplosion:     return "Detonates 3D GPU Navier-Stokes explosion (TNT kg + Radius)";
    case BpNodeKind::SendSignal:           return "Actor rules \"On Signal <name>\" fire";
    case BpNodeKind::EventOnSignal:        return "An actor rule sent <name> to the Player";
    default:                               return "";
    }
}

// ============================================================================
// PawnBlueprintGraph — Construction, Editing & Validation
// ============================================================================

PawnBlueprintGraph::PawnBlueprintGraph() {
    build_preset(PawnPresetTemplate::FpsTacticalShooter);
}

void PawnBlueprintGraph::clear() {
    nodes_.clear();
    wires_.clear();
    delayed_execs_.clear();
    bool_vars_.clear();
    float_vars_.clear();
    next_node_id_ = 1;
    next_wire_id_ = 1;
    load_issues_.clear();
}

void PawnBlueprintGraph::populate_pins_for_kind(BpNode& n) {
    n.inputs.clear();
    n.outputs.clear();
    auto in  = [&](const char* name, BpPinType t) { n.inputs.push_back({name, t, false}); };
    auto out = [&](const char* name, BpPinType t) { n.outputs.push_back({name, t, true}); };

    switch (n.kind) {
    // Events
    case BpNodeKind::EventOnPlayStart:
    case BpNodeKind::EventOnJump:
    case BpNodeKind::EventOnSprintStart:
    case BpNodeKind::EventOnSprintStop:
    case BpNodeKind::EventOnFire:
    case BpNodeKind::EventOnReload:
    case BpNodeKind::EventOnInteract:
    case BpNodeKind::EventOnHolster:
        out("Exec", BpPinType::Exec);
        break;
    case BpNodeKind::EventOnTick:
        out("Exec", BpPinType::Exec);
        out("DeltaTime", BpPinType::Float);
        break;
    case BpNodeKind::EventOnLanded:
        out("Exec", BpPinType::Exec);
        out("ImpactSpd", BpPinType::Float);
        break;
    case BpNodeKind::EventOnCrouchToggle:
        out("Exec", BpPinType::Exec);
        out("IsCrouch", BpPinType::Bool);
        break;
    case BpNodeKind::EventOnCameraToggle:
        out("Exec", BpPinType::Exec);
        out("IsTPS", BpPinType::Bool);
        break;
    case BpNodeKind::EventOnFootstep:
        out("Exec", BpPinType::Exec);
        out("Speed", BpPinType::Float);
        break;

    // Flow Control
    case BpNodeKind::FlowBranch:
        in("Exec", BpPinType::Exec);
        in("Condition", BpPinType::Bool);
        out("True", BpPinType::Exec);
        out("False", BpPinType::Exec);
        break;
    case BpNodeKind::FlowSequence:
        in("Exec", BpPinType::Exec);
        out("Then 0", BpPinType::Exec);
        out("Then 1", BpPinType::Exec);
        out("Then 2", BpPinType::Exec);
        break;
    case BpNodeKind::FlowDoOnce:
        in("Exec", BpPinType::Exec);
        out("Completed", BpPinType::Exec);
        break;
    case BpNodeKind::FlowCooldown:
        in("Exec", BpPinType::Exec);
        in("Seconds", BpPinType::Float);
        out("Ready", BpPinType::Exec);
        n.param_float = 0.5f;
        break;
    case BpNodeKind::FlowFlipFlop:
        in("Exec", BpPinType::Exec);
        out("A", BpPinType::Exec);
        out("B", BpPinType::Exec);
        out("IsA", BpPinType::Bool);
        break;
    case BpNodeKind::FlowDelay:
        in("Exec", BpPinType::Exec);
        in("Seconds", BpPinType::Float);
        out("After", BpPinType::Exec);
        n.param_float = 0.35f;
        break;

    // Camera
    case BpNodeKind::CamSetPerspective:
        in("Exec", BpPinType::Exec);
        out("Then", BpPinType::Exec);
        n.param_int = static_cast<i32>(CameraPerspective::ThirdPersonRight);
        break;
    case BpNodeKind::CamTogglePerspective:
    case BpNodeKind::CamSwapShoulder:
        in("Exec", BpPinType::Exec);
        out("Then", BpPinType::Exec);
        break;
    case BpNodeKind::CamSetDistance:
        in("Exec", BpPinType::Exec);
        in("Distance", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_float = 3.4f;
        break;
    case BpNodeKind::CamSetFov:
        in("Exec", BpPinType::Exec);
        in("FOV", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_float = 72.0f;
        break;
    case BpNodeKind::CamAddShake:
        in("Exec", BpPinType::Exec);
        in("Trauma", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_float = 0.35f;
        break;

    // Movement & Queries
    case BpNodeKind::MoveSetSpeedScale:
        in("Exec", BpPinType::Exec);
        in("Scale", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_float = 1.0f;
        break;
    case BpNodeKind::MoveAddImpulse:
        in("Exec", BpPinType::Exec);
        in("Impulse", BpPinType::Vec3);
        out("Then", BpPinType::Exec);
        n.param_vec3 = {0.0f, 5.5f, 0.0f};
        break;
    case BpNodeKind::MoveSetGravityScale:
        in("Exec", BpPinType::Exec);
        in("GravityX", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_float = 1.0f;
        break;
    case BpNodeKind::PawnModifyHealth:
        in("Exec", BpPinType::Exec);
        in("Delta", BpPinType::Float);
        out("Then", BpPinType::Exec);
        out("Health", BpPinType::Float);
        n.param_float = 15.0f;
        break;
    case BpNodeKind::GetPawnSpeed:
        out("Speed", BpPinType::Float);
        out("Norm01", BpPinType::Float);
        break;
    case BpNodeKind::GetPawnFlag:
        out("Value", BpPinType::Bool);
        n.param_int = 0; // IsMoving
        break;
    case BpNodeKind::MathCompareFloat:
        in("A", BpPinType::Float);
        in("B", BpPinType::Float);
        out("Result", BpPinType::Bool);
        n.param_int = 0; // >
        n.param_float = 5.0f;
        break;
    case BpNodeKind::ToggleFlashlight:
        in("Exec", BpPinType::Exec);
        out("Then", BpPinType::Exec);
        out("IsOn", BpPinType::Bool);
        break;

    // Animation
    case BpNodeKind::AnimPlaySlot:
    case BpNodeKind::AnimPlayUpperBody:
        in("Exec", BpPinType::Exec);
        out("Then", BpPinType::Exec);
        n.param_int = static_cast<i32>(n.kind == BpNodeKind::AnimPlayUpperBody ? AnimSlot::Shoot : AnimSlot::Interact);
        n.param_float = 0.12f; // blend in
        n.param_float2 = 1.0f; // play rate
        break;
    case BpNodeKind::AnimCrossfadeState:
        in("Exec", BpPinType::Exec);
        in("StateName", BpPinType::String);
        out("Then", BpPinType::Exec);
        n.param_str = "Idle";
        n.param_float = 0.16f;
        break;
    case BpNodeKind::AnimSetPlayRate:
        in("Exec", BpPinType::Exec);
        in("Rate", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_float = 1.0f;
        break;
    case BpNodeKind::AnimSetAimWeight:
        in("Exec", BpPinType::Exec);
        in("Weight", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_float = 1.0f;
        break;

    // Audio & FX
    case BpNodeKind::AudioPlayCue:
        in("Exec", BpPinType::Exec);
        in("Volume", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_int = static_cast<i32>(PawnAudioCue::Interact);
        n.param_float = 0.9f;
        break;
    case BpNodeKind::AudioPlayCustomWav:
        in("Exec", BpPinType::Exec);
        in("WavPath", BpPinType::String);
        out("Then", BpPinType::Exec);
        n.param_float = 0.9f;
        n.param_str = "Audio/custom.wav";
        break;
    case BpNodeKind::FxMuzzleFlash:
        in("Exec", BpPinType::Exec);
        out("Then", BpPinType::Exec);
        break;
    case BpNodeKind::DebugPrintLog:
        in("Exec", BpPinType::Exec);
        in("Message", BpPinType::String);
        out("Then", BpPinType::Exec);
        n.param_str = "Pawn Event Fired!";
        break;

    // Variables
    case BpNodeKind::VarSetBool:
        in("Exec", BpPinType::Exec);
        in("Value", BpPinType::Bool);
        out("Then", BpPinType::Exec);
        n.param_str = "MyFlag";
        n.param_bool = true;
        break;
    case BpNodeKind::VarGetBool:
        out("Value", BpPinType::Bool);
        n.param_str = "MyFlag";
        break;
    case BpNodeKind::VarSetFloat:
        in("Exec", BpPinType::Exec);
        in("Value", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_str = "MyNumber";
        n.param_float = 1.0f;
        break;
    case BpNodeKind::VarGetFloat:
        out("Value", BpPinType::Float);
        n.param_str = "MyNumber";
        break;

    // UI & HUD
    case BpNodeKind::UiShowPanel:
    case BpNodeKind::UiHidePanel:
        in("Exec", BpPinType::Exec);
        out("Then", BpPinType::Exec);
        n.param_str = "mission_complete";
        break;
    case BpNodeKind::EventOnUiCommand:
        out("Exec", BpPinType::Exec);
        n.param_str = "OpenGate";
        break;
    case BpNodeKind::SendSignal:
        in("Exec", BpPinType::Exec);
        in("Value", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_str = "player.alarm";
        n.param_float = 0.0f;
        break;
    case BpNodeKind::EventOnSignal:
        out("Exec", BpPinType::Exec);
        n.param_str = "player.reward";
        break;
    case BpNodeKind::UiNotify:
        in("Exec", BpPinType::Exec);
        in("Duration", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_str = "OBJECTIVE UPDATED | Reach Extraction | toast";
        n.param_float = 3.8f;
        break;
    case BpNodeKind::UiSetImage:
        in("Exec", BpPinType::Exec);
        out("Then", BpPinType::Exec);
        n.param_str = "bp.WeaponIcon=assets/ui/nova_icon.png";
        break;
    case BpNodeKind::UiWorldMarker:
        in("Exec", BpPinType::Exec);
        in("Progress", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_str = "interact | [E] Objective";
        n.param_float = -1.0f;
        n.param_bool = false;
        break;
    case BpNodeKind::TriggerExplosion:
        in("Exec", BpPinType::Exec);
        in("TNT (kg)", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_str = "2"; // Preset 2 = Fuel Barrel (0..7)
        n.param_float = 12.0f;
        n.param_float2 = 6.8f;
        break;

    // Locomotion
    case BpNodeKind::LocoSetStrafeMode:
        in("Exec", BpPinType::Exec);
        in("Strafe", BpPinType::Bool);
        out("Then", BpPinType::Exec);
        n.param_bool = true;
        break;
    case BpNodeKind::LocoSetTurnInPlace:
        in("Exec", BpPinType::Exec);
        in("Enabled", BpPinType::Bool);
        in("Threshold", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_bool = true;
        n.param_float = 70.0f;
        break;
    case BpNodeKind::GetLocoDirection:
        out("Angle", BpPinType::Float);
        out("Strafing", BpPinType::Bool);
        out("Turning", BpPinType::Bool);
        break;

    // Weapon
    case BpNodeKind::AnimSetArmed:
        in("Exec", BpPinType::Exec);
        in("Armed", BpPinType::Bool);
        out("Then", BpPinType::Exec);
        n.param_bool = true;
        break;
    case BpNodeKind::AnimToggleArmed:
        in("Exec", BpPinType::Exec);
        out("Then", BpPinType::Exec);
        break;
    case BpNodeKind::GetIsArmed:
        out("Armed", BpPinType::Bool);
        break;
    case BpNodeKind::AnimSetMotionAssist:
        in("Exec", BpPinType::Exec);
        in("Enabled", BpPinType::Bool);
        in("Strength", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_bool = true;
        n.param_float = 1.0f;
        break;
    case BpNodeKind::AnimRecoilKick:
        in("Exec", BpPinType::Exec);
        in("Intensity", BpPinType::Float);
        out("Then", BpPinType::Exec);
        n.param_float = 1.0f;
        break;
    default:
        break;
    }
}

u32 PawnBlueprintGraph::add_node(BpNodeKind kind, const Vec2& pos) {
    BpNode n;
    n.id = next_node_id_++;
    n.kind = kind;
    n.pos = pos;
    populate_pins_for_kind(n);
    nodes_.push_back(std::move(n));
    return nodes_.back().id;
}

bool PawnBlueprintGraph::remove_node(u32 node_id) {
    const usize before = nodes_.size();
    std::erase_if(nodes_, [node_id](const BpNode& n) { return n.id == node_id; });
    if (nodes_.size() == before) return false;
    std::erase_if(wires_, [node_id](const BpWire& w) { return w.from_node == node_id || w.to_node == node_id; });
    std::erase_if(delayed_execs_, [node_id](const BpDelayedExec& d) { return d.node_id == node_id; });
    return true;
}

BpNode* PawnBlueprintGraph::find_node(u32 id) noexcept {
    for (BpNode& n : nodes_) {
        if (n.id == id) return &n;
    }
    return nullptr;
}

const BpNode* PawnBlueprintGraph::find_node(u32 id) const noexcept {
    for (const BpNode& n : nodes_) {
        if (n.id == id) return &n;
    }
    return nullptr;
}

bool PawnBlueprintGraph::can_connect(u32 from_node, i32 from_pin, u32 to_node, i32 to_pin) const noexcept {
    if (from_node == to_node) return false;
    const BpNode* fn = find_node(from_node);
    const BpNode* tn = find_node(to_node);
    if (!fn || !tn) return false;
    if (from_pin < 0 || static_cast<usize>(from_pin) >= fn->outputs.size()) return false;
    if (to_pin < 0 || static_cast<usize>(to_pin) >= tn->inputs.size()) return false;
    const BpPinType ft = fn->outputs[static_cast<usize>(from_pin)].type;
    const BpPinType tt = tn->inputs[static_cast<usize>(to_pin)].type;
    return bp_pins_compatible(ft, tt);
}

u32 PawnBlueprintGraph::connect(u32 from_node, i32 from_pin, u32 to_node, i32 to_pin) {
    if (!can_connect(from_node, from_pin, to_node, to_pin)) return 0;
    const BpNode* fn = find_node(from_node);
    const BpPinType ft = fn->outputs[static_cast<usize>(from_pin)].type;

    // Prevent duplicate exact wire
    for (const BpWire& w : wires_) {
        if (w.from_node == from_node && w.from_pin == from_pin && w.to_node == to_node && w.to_pin == to_pin) {
            return w.id;
        }
    }
    // Exec outputs are 1-to-1; data inputs are 1-to-1
    if (ft == BpPinType::Exec) {
        std::erase_if(wires_, [&](const BpWire& w) { return w.from_node == from_node && w.from_pin == from_pin; });
    } else {
        std::erase_if(wires_, [&](const BpWire& w) { return w.to_node == to_node && w.to_pin == to_pin; });
    }

    BpWire w;
    w.id = next_wire_id_++;
    w.from_node = from_node;
    w.from_pin = from_pin;
    w.to_node = to_node;
    w.to_pin = to_pin;
    wires_.push_back(w);
    return w.id;
}

bool PawnBlueprintGraph::disconnect(u32 wire_id) {
    const usize before = wires_.size();
    std::erase_if(wires_, [wire_id](const BpWire& w) { return w.id == wire_id; });
    return wires_.size() != before;
}

void PawnBlueprintGraph::disconnect_pin(u32 node_id, bool is_output, i32 pin_index) {
    std::erase_if(wires_, [&](const BpWire& w) {
        return is_output ? (w.from_node == node_id && w.from_pin == pin_index)
                         : (w.to_node == node_id && w.to_pin == pin_index);
    });
}

// ============================================================================
// 4 Built-in 1-Click Starter Blueprint Presets
// ============================================================================

void PawnBlueprintGraph::build_preset(PawnPresetTemplate preset, PawnMovementConfig* move_cfg,
                                      PawnCameraConfig* cam_cfg) {
    clear();
    if (preset == PawnPresetTemplate::FpsTacticalShooter) {
        graph_name = "FPS_Tactical_Shooter_BP";
        if (cam_cfg) {
            cam_cfg->perspective = CameraPerspective::FirstPerson;
            cam_cfg->preferred_tps = CameraPerspective::ThirdPersonRight;
            cam_cfg->fps_fov_deg = 70.0f;
            cam_cfg->ads_fov_deg = 48.0f;
            cam_cfg->tps_distance = 3.2f;
        }
        if (move_cfg) {
            move_cfg->walk_speed = 3.6f;
            move_cfg->run_speed = 5.2f;
            move_cfg->sprint_speed = 7.2f;
            move_cfg->tps_rotation = RotationPolicy::StrafeToCamera;
            move_cfg->max_air_jumps = 0;
        }
        // Row 1: OnPlayStart -> SetCameraMode(FPS) -> PrintLog
        const u32 n_start = add_node(BpNodeKind::EventOnPlayStart, {40, 40});
        const u32 n_cam   = add_node(BpNodeKind::CamSetPerspective, {300, 40});
        find_node(n_cam)->param_int = static_cast<i32>(CameraPerspective::FirstPerson);
        const u32 n_log   = add_node(BpNodeKind::DebugPrintLog, {560, 40});
        find_node(n_log)->param_str = "FPS Tactical Pawn Ready (V: TPS, C: Slide)";
        connect(n_start, 0, n_cam, 0);
        connect(n_cam, 0, n_log, 0);

        // Row 2: OnFire -> Sequence -> [0: PlayUpperBody(Shoot), 1: AddCameraShake(0.28), 2: FxMuzzleFlash]
        const u32 n_fire  = add_node(BpNodeKind::EventOnFire, {40, 190});
        const u32 n_seq   = add_node(BpNodeKind::FlowSequence, {280, 190});
        const u32 n_sh_an = add_node(BpNodeKind::AnimPlayUpperBody, {540, 150});
        find_node(n_sh_an)->param_int = static_cast<i32>(AnimSlot::Shoot);
        const u32 n_shake = add_node(BpNodeKind::CamAddShake, {540, 265});
        find_node(n_shake)->param_float = 0.28f;
        const u32 n_fx    = add_node(BpNodeKind::FxMuzzleFlash, {540, 380});
        connect(n_fire, 0, n_seq, 0);
        connect(n_seq, 0, n_sh_an, 0);
        connect(n_seq, 1, n_shake, 0);
        connect(n_seq, 2, n_fx, 0);

        // Row 3: OnReload -> PlayUpperBody(Reload) -> PlaySoundCue(Reload)
        const u32 n_rel   = add_node(BpNodeKind::EventOnReload, {40, 350});
        const u32 n_rel_a = add_node(BpNodeKind::AnimPlayUpperBody, {280, 350});
        find_node(n_rel_a)->param_int = static_cast<i32>(AnimSlot::Reload);
        connect(n_rel, 0, n_rel_a, 0);

        // Row 4: OnInteract -> PlayAnimSlot(Interact) -> ToggleFlashlight
        const u32 n_int   = add_node(BpNodeKind::EventOnInteract, {40, 490});
        const u32 n_fl    = add_node(BpNodeKind::ToggleFlashlight, {280, 490});
        const u32 n_isnd  = add_node(BpNodeKind::AudioPlayCue, {540, 490});
        find_node(n_isnd)->param_int = static_cast<i32>(PawnAudioCue::Interact);
        connect(n_int, 0, n_fl, 0);
        connect(n_fl, 0, n_isnd, 0);
    } else if (preset == PawnPresetTemplate::TpsActionAdventure) {
        graph_name = "TPS_Action_Adventure_BP";
        if (cam_cfg) {
            cam_cfg->perspective = CameraPerspective::ThirdPersonRight;
            cam_cfg->preferred_tps = CameraPerspective::ThirdPersonRight;
            cam_cfg->tps_distance = 3.5f;
            cam_cfg->tps_shoulder_x = 0.58f;
            cam_cfg->tps_fov_deg = 66.0f;
        }
        if (move_cfg) {
            move_cfg->walk_speed = 3.4f;
            move_cfg->run_speed = 5.6f;
            move_cfg->sprint_speed = 7.8f;
            move_cfg->tps_rotation = RotationPolicy::OrientToMovement;
            move_cfg->max_air_jumps = 0;
        }
        const u32 n_start = add_node(BpNodeKind::EventOnPlayStart, {40, 40});
        const u32 n_cam   = add_node(BpNodeKind::CamSetPerspective, {300, 40});
        find_node(n_cam)->param_int = static_cast<i32>(CameraPerspective::ThirdPersonRight);
        const u32 n_log   = add_node(BpNodeKind::DebugPrintLog, {560, 40});
        find_node(n_log)->param_str = "TPS Adventure Ready (V: FPS, Q: Shoulder, C: Slide)";
        connect(n_start, 0, n_cam, 0);
        connect(n_cam, 0, n_log, 0);

        // OnLanded -> CompareFloat(ImpactSpd > 6.0) -> Branch -> AddCameraShake(0.45)
        const u32 n_land  = add_node(BpNodeKind::EventOnLanded, {40, 190});
        const u32 n_cmp   = add_node(BpNodeKind::MathCompareFloat, {260, 270});
        find_node(n_cmp)->param_int = 0; // >
        find_node(n_cmp)->param_float = 6.0f;
        const u32 n_br    = add_node(BpNodeKind::FlowBranch, {490, 190});
        const u32 n_shk   = add_node(BpNodeKind::CamAddShake, {730, 190});
        find_node(n_shk)->param_float = 0.45f;
        connect(n_land, 0, n_br, 0);
        connect(n_land, 1, n_cmp, 0);
        connect(n_cmp, 0, n_br, 1);
        connect(n_br, 0, n_shk, 0);

        // OnInteract -> PlayAnimSlot(Interact) -> PlaySoundCue
        const u32 n_int   = add_node(BpNodeKind::EventOnInteract, {40, 400});
        const u32 n_anim  = add_node(BpNodeKind::AnimPlaySlot, {290, 400});
        find_node(n_anim)->param_int = static_cast<i32>(AnimSlot::Interact);
        const u32 n_snd   = add_node(BpNodeKind::AudioPlayCue, {550, 400});
        find_node(n_snd)->param_int = static_cast<i32>(PawnAudioCue::Interact);
        connect(n_int, 0, n_anim, 0);
        connect(n_anim, 0, n_snd, 0);
    } else if (preset == PawnPresetTemplate::HybridStealthParkour) {
        graph_name = "Hybrid_Stealth_Parkour_BP";
        if (cam_cfg) {
            cam_cfg->perspective = CameraPerspective::ThirdPersonRight;
            cam_cfg->preferred_tps = CameraPerspective::ThirdPersonRight;
            cam_cfg->tps_distance = 3.1f;
            cam_cfg->sprint_fov_kick_deg = 10.5f;
        }
        if (move_cfg) {
            move_cfg->walk_speed = 3.8f;
            move_cfg->run_speed = 6.0f;
            move_cfg->sprint_speed = 8.6f;
            move_cfg->jump_height = 1.45f;
            move_cfg->max_air_jumps = 1; // Double jump!
            move_cfg->tps_rotation = RotationPolicy::OrientToMovement;
        }
        const u32 n_start = add_node(BpNodeKind::EventOnPlayStart, {40, 40});
        const u32 n_log   = add_node(BpNodeKind::DebugPrintLog, {300, 40});
        find_node(n_log)->param_str = "Hybrid Parkour Ready (Double Jump + Sprint Boost)";
        connect(n_start, 0, n_log, 0);

        // OnSprintStart -> SetMoveSpeedScale(1.15)
        const u32 n_sp0   = add_node(BpNodeKind::EventOnSprintStart, {40, 180});
        const u32 n_spd1  = add_node(BpNodeKind::MoveSetSpeedScale, {300, 180});
        find_node(n_spd1)->param_float = 1.15f;
        connect(n_sp0, 0, n_spd1, 0);

        // OnSprintStop -> SetMoveSpeedScale(1.0)
        const u32 n_sp1   = add_node(BpNodeKind::EventOnSprintStop, {40, 310});
        const u32 n_spd0  = add_node(BpNodeKind::MoveSetSpeedScale, {300, 310});
        find_node(n_spd0)->param_float = 1.0f;
        connect(n_sp1, 0, n_spd0, 0);

        // OnJump -> AddCameraShake(0.16)
        const u32 n_jmp   = add_node(BpNodeKind::EventOnJump, {40, 440});
        const u32 n_shk   = add_node(BpNodeKind::CamAddShake, {300, 440});
        find_node(n_shk)->param_float = 0.16f;
        connect(n_jmp, 0, n_shk, 0);
    } else if (preset == PawnPresetTemplate::TpsSideLocomotion) {
        // Pairs with the ROBOOT TPS locomotion pack. Speeds stay as the pack set them (clip-accurate).
        graph_name = "TPS_Side_Locomotion_BP";
        if (cam_cfg) {
            cam_cfg->perspective = CameraPerspective::ThirdPersonRight;
            cam_cfg->preferred_tps = CameraPerspective::ThirdPersonRight;
            cam_cfg->tps_distance = 2.85f;
            cam_cfg->tps_shoulder_x = 0.58f;
            cam_cfg->tps_pivot_height = 1.52f;
        }
        if (move_cfg) {
            move_cfg->tps_rotation = RotationPolicy::StrafeToCamera;
            move_cfg->tps_turn_in_place = true;
            move_cfg->turn_in_place_threshold_deg = 70.0f;
        }
        // Row 1: OnPlayStart -> TPS Right -> Distance 2.85 -> Strafe ON -> Turn In Place ON (70) -> Log
        const u32 n_start = add_node(BpNodeKind::EventOnPlayStart, {40, 40});
        const u32 n_cam   = add_node(BpNodeKind::CamSetPerspective, {260, 40});
        find_node(n_cam)->param_int = static_cast<i32>(CameraPerspective::ThirdPersonRight);
        const u32 n_dist  = add_node(BpNodeKind::CamSetDistance, {480, 40});
        find_node(n_dist)->param_float = 2.85f;
        const u32 n_str   = add_node(BpNodeKind::LocoSetStrafeMode, {700, 40});
        find_node(n_str)->param_bool = true;
        const u32 n_tip   = add_node(BpNodeKind::LocoSetTurnInPlace, {920, 40});
        const u32 n_ma    = add_node(BpNodeKind::AnimSetMotionAssist, {1140, 40});
        find_node(n_ma)->param_bool = true;
        find_node(n_ma)->param_float = 1.0f;
        const u32 n_log   = add_node(BpNodeKind::DebugPrintLog, {1360, 40});
        find_node(n_log)->param_str = "TPS Side Locomotion ready (Alt: walk, Shift: sprint, Q: shoulder, V: FPS, 1: pistol)";
        connect(n_start, 0, n_cam, 0);
        connect(n_cam, 0, n_dist, 0);
        connect(n_dist, 0, n_str, 0);
        connect(n_str, 0, n_tip, 0);
        connect(n_tip, 0, n_ma, 0);
        connect(n_ma, 0, n_log, 0);

        // Row 2: OnSprintStart -> Strafe OFF (sprint faces where you run, uses the forward run clip)
        const u32 n_sp0  = add_node(BpNodeKind::EventOnSprintStart, {40, 210});
        const u32 n_off  = add_node(BpNodeKind::LocoSetStrafeMode, {300, 210});
        find_node(n_off)->param_bool = false;
        connect(n_sp0, 0, n_off, 0);

        // Row 3: OnSprintStop -> Strafe ON (back to camera-facing strafe locomotion)
        const u32 n_sp1  = add_node(BpNodeKind::EventOnSprintStop, {40, 330});
        const u32 n_on   = add_node(BpNodeKind::LocoSetStrafeMode, {300, 330});
        find_node(n_on)->param_bool = true;
        connect(n_sp1, 0, n_on, 0);

        // Row 4: OnLanded -> (ImpactSpd > 6) -> Branch -> Camera Shake 0.3
        const u32 n_land = add_node(BpNodeKind::EventOnLanded, {40, 460});
        const u32 n_cmp  = add_node(BpNodeKind::MathCompareFloat, {300, 560});
        find_node(n_cmp)->param_int = 0;
        find_node(n_cmp)->param_float = 6.0f;
        const u32 n_br   = add_node(BpNodeKind::FlowBranch, {540, 460});
        const u32 n_shk  = add_node(BpNodeKind::CamAddShake, {780, 460});
        find_node(n_shk)->param_float = 0.30f;
        connect(n_land, 0, n_br, 0);
        connect(n_land, 1, n_cmp, 0);
        connect(n_cmp, 0, n_br, 1);
        connect(n_br, 0, n_shk, 0);

        // Row 5: OnDraw/Holster (1) -> Toggle Armed (pistol clips + weapon in hand, when an armed pack is loaded)
        const u32 n_hol = add_node(BpNodeKind::EventOnHolster, {40, 680});
        const u32 n_arm = add_node(BpNodeKind::AnimToggleArmed, {300, 680});
        connect(n_hol, 0, n_arm, 0);
    } else {
        graph_name = "Custom_Pawn_BP";
        add_node(BpNodeKind::EventOnPlayStart, {60, 80});
        add_node(BpNodeKind::EventOnTick, {60, 220});
    }
}

// ============================================================================
// Runtime VM Execution (Cycle-Safe, Step-Bounded, Live Wire Pulses)
// ============================================================================

void PawnBlueprintGraph::reset_runtime() {
    delayed_execs_.clear();
    bool_vars_.clear();
    float_vars_.clear();
    for (BpNode& n : nodes_) {
        n.exec_pulse = 0.0f;
        n.do_once_done = false;
        n.flip_flop_b = false;
        n.cooldown_remaining = 0.0f;
    }
    for (BpWire& w : wires_) {
        w.exec_pulse = 0.0f;
    }
}

bool PawnBlueprintGraph::get_bool_var(const std::string& name, bool def) const {
    if (auto it = bool_vars_.find(name); it != bool_vars_.end()) return it->second;
    return def;
}

f32 PawnBlueprintGraph::get_float_var(const std::string& name, f32 def) const {
    if (auto it = float_vars_.find(name); it != float_vars_.end()) return it->second;
    return def;
}

void PawnBlueprintGraph::tick_and_dispatch(BpExecContext& ctx) {
    const f32 safe_dt = std::clamp(ctx.dt, 0.0f, 0.1f);

    // Decay visual pulses & cooldowns
    for (BpNode& n : nodes_) {
        n.exec_pulse = std::max(0.0f, n.exec_pulse - safe_dt * 2.2f);
        n.cooldown_remaining = std::max(0.0f, n.cooldown_remaining - safe_dt);
    }
    for (BpWire& w : wires_) {
        w.exec_pulse = std::max(0.0f, w.exec_pulse - safe_dt * 2.2f);
    }

    if (!enabled || !ctx.state) return;

    // Advance delayed exec timers
    for (usize i = 0; i < delayed_execs_.size();) {
        delayed_execs_[i].remaining_sec -= safe_dt;
        if (delayed_execs_[i].remaining_sec <= 0.0f) {
            const BpDelayedExec ready = delayed_execs_[i];
            delayed_execs_.erase(delayed_execs_.begin() + static_cast<std::ptrdiff_t>(i));
            u32 budget = 128;
            execute_from_output_pin(ready.node_id, ready.output_pin, ctx, budget);
        } else {
            ++i;
        }
    }

    // Dispatch automatic Pawn edge events
    const PawnRuntimeState& st = *ctx.state;
    if (st.ev_jumped)          trigger_event(BpNodeKind::EventOnJump, ctx);
    if (st.ev_landed)          trigger_event(BpNodeKind::EventOnLanded, ctx);
    if (st.ev_sprint_started)  trigger_event(BpNodeKind::EventOnSprintStart, ctx);
    if (st.ev_sprint_stopped)  trigger_event(BpNodeKind::EventOnSprintStop, ctx);
    if (st.ev_crouch_toggled)  trigger_event(BpNodeKind::EventOnCrouchToggle, ctx);
    if (st.ev_camera_toggled)  trigger_event(BpNodeKind::EventOnCameraToggle, ctx);
    if (st.ev_footstep)        trigger_event(BpNodeKind::EventOnFootstep, ctx);
    if (st.ev_fired)           trigger_event(BpNodeKind::EventOnFire, ctx);
    if (st.ev_reloaded)        trigger_event(BpNodeKind::EventOnReload, ctx);
    if (st.ev_interacted)      trigger_event(BpNodeKind::EventOnInteract, ctx);
    if (st.ev_holster_toggled) trigger_event(BpNodeKind::EventOnHolster, ctx);

    trigger_event(BpNodeKind::EventOnTick, ctx);
}

void PawnBlueprintGraph::trigger_event(BpNodeKind event_kind, BpExecContext& ctx) {
    if (!enabled) return;
    u32 budget = 256;
    for (BpNode& n : nodes_) {
        if (n.kind == event_kind) {
            n.exec_pulse = 1.0f;
            execute_from_output_pin(n.id, 0, ctx, budget);
        }
    }
}

void PawnBlueprintGraph::trigger_named_event(BpNodeKind event_kind, std::string_view name, BpExecContext& ctx) {
    if (!enabled) return;
    u32 budget = 256;
    for (BpNode& n : nodes_) {
        if (n.kind == event_kind && n.param_str == name) {
            n.exec_pulse = 1.0f;
            execute_from_output_pin(n.id, 0, ctx, budget);
        }
    }
}

void PawnBlueprintGraph::execute_from_output_pin(u32 node_id, i32 out_pin, BpExecContext& ctx, u32& step_budget) {
    if (step_budget == 0) return;
    for (BpWire& w : wires_) {
        if (w.from_node == node_id && w.from_pin == out_pin) {
            w.exec_pulse = 1.0f;
            if (BpNode* target = find_node(w.to_node)) {
                execute_node(*target, ctx, step_budget);
            }
            return;
        }
    }
}

bool PawnBlueprintGraph::eval_bool_from(const BpNode& src, i32 src_pin, const BpExecContext& ctx, int depth) const {
    (void)src_pin;
    switch (src.kind) {
    case BpNodeKind::EventOnCrouchToggle:
        return ctx.state ? ctx.state->is_crouching : false;
    case BpNodeKind::EventOnCameraToggle:
        return ctx.cam_cfg ? is_third_person(ctx.cam_cfg->perspective) : false;
    case BpNodeKind::FlowFlipFlop:
        return !src.flip_flop_b;
    case BpNodeKind::ToggleFlashlight:
        return ctx.state ? ctx.state->flashlight_on : false;
    case BpNodeKind::GetPawnFlag:
        if (!ctx.state) return false;
        switch (src.param_int) {
        case 0: return ctx.state->is_moving;
        case 1: return ctx.state->grounded;
        case 2: return ctx.state->is_sprinting;
        case 3: return ctx.state->is_crouching;
        case 4: return ctx.state->is_sliding;
        case 5: return ctx.state->is_aiming;
        case 6: return ctx.cam_cfg ? is_third_person(ctx.cam_cfg->perspective) : false;
        default: return false;
        }
    case BpNodeKind::MathCompareFloat: {
        const f32 a = eval_float_input(src, 0, ctx, 0.0f, depth + 1);
        const f32 b = eval_float_input(src, 1, ctx, src.param_float, depth + 1);
        switch (src.param_int) {
        case 0: return a > b;
        case 1: return a < b;
        case 2: return a >= b;
        case 3: return a <= b;
        case 4: return std::abs(a - b) < 1e-3f;
        default: return a > b;
        }
    }
    case BpNodeKind::VarGetBool:
        return get_bool_var(src.param_str, src.param_bool);
    case BpNodeKind::GetIsArmed:
        if (ctx.animator) return ctx.animator->is_armed();
        return ctx.state ? ctx.state->is_armed : false;
    case BpNodeKind::GetLocoDirection:
        if (!ctx.state) return false;
        if (src_pin == 2) return ctx.state->anim_turning;
        return ctx.state->active_anim_slot == AnimSlot::StrafeLeft || ctx.state->active_anim_slot == AnimSlot::StrafeRight ||
               ctx.state->active_anim_slot == AnimSlot::RunLeft || ctx.state->active_anim_slot == AnimSlot::RunRight;
    default:
        return false;
    }
}

f32 PawnBlueprintGraph::eval_float_from(const BpNode& src, i32 src_pin, const BpExecContext& ctx, int /*depth*/) const {
    switch (src.kind) {
    case BpNodeKind::EventOnTick:     return ctx.dt;
    case BpNodeKind::EventOnLanded:   return ctx.state ? ctx.state->last_land_speed : 0.0f;
    case BpNodeKind::EventOnFootstep: return ctx.state ? ctx.state->horizontal_speed : 0.0f;
    case BpNodeKind::GetPawnSpeed:
        if (!ctx.state) return 0.0f;
        return (src_pin == 1) ? ctx.state->normalized_speed : ctx.state->horizontal_speed;
    case BpNodeKind::PawnModifyHealth:
        return ctx.state ? ctx.state->health : 100.0f;
    case BpNodeKind::VarGetFloat:
        return get_float_var(src.param_str, src.param_float);
    case BpNodeKind::GetLocoDirection: {
        if (!ctx.state || ctx.state->horizontal_speed < 0.2f) return 0.0f;
        const PawnRuntimeState& s = *ctx.state;
        const f32 c = std::cos(s.body_yaw), sn = std::sin(s.body_yaw);
        const f32 v_fwd = s.velocity.x * c + s.velocity.z * sn;
        const f32 v_right = -s.velocity.x * sn + s.velocity.z * c;
        return math::degrees(std::atan2(v_right, v_fwd));
    }
    default:
        return 0.0f;
    }
}

// Data inputs pull their value from the wired source pin. Bool <-> Float wires convert on the fly.
bool PawnBlueprintGraph::eval_bool_input(const BpNode& node, i32 in_pin, const BpExecContext& ctx, bool fallback,
                                         int depth) const {
    if (depth > 16) return fallback;
    for (const BpWire& w : wires_) {
        if (w.to_node != node.id || w.to_pin != in_pin) continue;
        const BpNode* src = find_node(w.from_node);
        if (!src || w.from_pin < 0 || static_cast<usize>(w.from_pin) >= src->outputs.size()) return fallback;
        if (src->outputs[static_cast<usize>(w.from_pin)].type == BpPinType::Float) {
            return std::abs(eval_float_from(*src, w.from_pin, ctx, depth + 1)) > 1e-6f;
        }
        return eval_bool_from(*src, w.from_pin, ctx, depth + 1);
    }
    return fallback;
}

f32 PawnBlueprintGraph::eval_float_input(const BpNode& node, i32 in_pin, const BpExecContext& ctx, f32 fallback,
                                         int depth) const {
    if (depth > 16) return fallback;
    for (const BpWire& w : wires_) {
        if (w.to_node != node.id || w.to_pin != in_pin) continue;
        const BpNode* src = find_node(w.from_node);
        if (!src || w.from_pin < 0 || static_cast<usize>(w.from_pin) >= src->outputs.size()) return fallback;
        if (src->outputs[static_cast<usize>(w.from_pin)].type == BpPinType::Bool) {
            return eval_bool_from(*src, w.from_pin, ctx, depth + 1) ? 1.0f : 0.0f;
        }
        return eval_float_from(*src, w.from_pin, ctx, depth + 1);
    }
    return fallback;
}

Vec3 PawnBlueprintGraph::eval_vec3_input(const BpNode& node, i32 in_pin, const BpExecContext& /*ctx*/,
                                         const Vec3& fallback, int /*depth*/) const {
    (void)node;
    (void)in_pin;
    return fallback;
}

std::string PawnBlueprintGraph::eval_string_input(const BpNode& node, i32 in_pin, const BpExecContext& /*ctx*/,
                                                  const std::string& fallback, int /*depth*/) const {
    (void)node;
    (void)in_pin;
    return fallback;
}

void PawnBlueprintGraph::execute_node(BpNode& node, BpExecContext& ctx, u32& step_budget) {
    if (step_budget == 0) return;
    --step_budget;
    node.exec_pulse = 1.0f;

    switch (node.kind) {
    // ---- Flow Control ----
    case BpNodeKind::FlowBranch: {
        const bool cond = eval_bool_input(node, 1, ctx, node.param_bool);
        execute_from_output_pin(node.id, cond ? 0 : 1, ctx, step_budget);
        return;
    }
    case BpNodeKind::FlowSequence: {
        execute_from_output_pin(node.id, 0, ctx, step_budget);
        execute_from_output_pin(node.id, 1, ctx, step_budget);
        execute_from_output_pin(node.id, 2, ctx, step_budget);
        return;
    }
    case BpNodeKind::FlowDoOnce: {
        if (!node.do_once_done) {
            node.do_once_done = true;
            execute_from_output_pin(node.id, 0, ctx, step_budget);
        }
        return;
    }
    case BpNodeKind::FlowCooldown: {
        if (node.cooldown_remaining <= 0.0f) {
            node.cooldown_remaining = std::max(0.01f, eval_float_input(node, 1, ctx, node.param_float));
            execute_from_output_pin(node.id, 0, ctx, step_budget);
        }
        return;
    }
    case BpNodeKind::FlowFlipFlop: {
        const i32 out_pin = node.flip_flop_b ? 1 : 0;
        node.flip_flop_b = !node.flip_flop_b;
        execute_from_output_pin(node.id, out_pin, ctx, step_budget);
        return;
    }
    case BpNodeKind::FlowDelay: {
        const f32 wait_sec = std::max(0.01f, eval_float_input(node, 1, ctx, node.param_float));
        delayed_execs_.push_back({node.id, 0, wait_sec});
        return;
    }

    // ---- Camera & Feel ----
    case BpNodeKind::CamSetPerspective:
        if (ctx.cam_cfg && ctx.state) {
            const auto p = static_cast<CameraPerspective>(
                std::clamp(node.param_int, 0, static_cast<i32>(CameraPerspective::Count) - 1));
            PawnController::set_camera_perspective(p, *ctx.cam_cfg, *ctx.state);
        }
        break;
    case BpNodeKind::CamTogglePerspective:
        if (ctx.cam_cfg && ctx.state && ctx.audio_events) {
            PawnController::toggle_camera_perspective(*ctx.cam_cfg, *ctx.state, *ctx.audio_events);
        }
        break;
    case BpNodeKind::CamSwapShoulder:
        if (ctx.cam_cfg && ctx.state) {
            PawnController::swap_shoulder(*ctx.cam_cfg, *ctx.state);
        }
        break;
    case BpNodeKind::CamSetDistance:
        if (ctx.cam_cfg) {
            const f32 d = eval_float_input(node, 1, ctx, node.param_float);
            ctx.cam_cfg->tps_distance = std::clamp(d, ctx.cam_cfg->tps_min_distance, ctx.cam_cfg->tps_max_distance);
        }
        break;
    case BpNodeKind::CamSetFov:
        if (ctx.cam_cfg) {
            const f32 fov = std::clamp(eval_float_input(node, 1, ctx, node.param_float), 35.0f, 115.0f);
            ctx.cam_cfg->fps_fov_deg = fov;
            ctx.cam_cfg->tps_fov_deg = fov;
        }
        break;
    case BpNodeKind::CamAddShake:
        if (ctx.state) {
            PawnController::add_camera_shake(eval_float_input(node, 1, ctx, node.param_float), *ctx.state);
        }
        break;

    // ---- Movement & Stats ----
    case BpNodeKind::MoveSetSpeedScale:
        if (ctx.state) {
            ctx.state->move_speed_scale = std::clamp(eval_float_input(node, 1, ctx, node.param_float), 0.1f, 4.0f);
        }
        break;
    case BpNodeKind::MoveAddImpulse:
        if (ctx.state) {
            PawnController::add_impulse(eval_vec3_input(node, 1, ctx, node.param_vec3), *ctx.state);
        }
        break;
    case BpNodeKind::MoveSetGravityScale:
        if (ctx.move_cfg) {
            ctx.move_cfg->gravity_scale = std::clamp(eval_float_input(node, 1, ctx, node.param_float), 0.1f, 4.0f);
        }
        break;
    case BpNodeKind::PawnModifyHealth:
        if (ctx.state) {
            const f32 d = eval_float_input(node, 1, ctx, node.param_float);
            ctx.state->health = std::clamp(ctx.state->health + d, 0.0f, ctx.state->max_health);
        }
        break;
    case BpNodeKind::ToggleFlashlight:
        if (ctx.state) {
            ctx.state->flashlight_on = !ctx.state->flashlight_on;
            if (ctx.action_events) {
                PawnActionEvent ae;
                ae.kind = PawnActionEvent::Kind::ToggleFlashlight;
                ae.scalar = ctx.state->flashlight_on ? 1.0f : 0.0f;
                ae.origin = ctx.state->camera.position;
                ae.direction = ctx.state->camera.forward;
                ctx.action_events->push_back(std::move(ae));
            }
        }
        break;

    // ---- Weapon / armed set ----
    case BpNodeKind::AnimSetArmed:
        if (ctx.animator) ctx.animator->set_armed(eval_bool_input(node, 1, ctx, node.param_bool));
        break;
    case BpNodeKind::AnimToggleArmed:
        if (ctx.animator) ctx.animator->set_armed(!ctx.animator->is_armed());
        break;

    // ---- Animation ----
    case BpNodeKind::AnimPlaySlot:
        if (ctx.animator) {
            const auto sl = static_cast<AnimSlot>(std::clamp(node.param_int, 0, static_cast<i32>(kAnimSlotCount) - 1));
            ctx.animator->trigger_slot_override(sl, std::max(0.0f, node.param_float),
                                                node.param_float2 > 0.05f ? node.param_float2 : 1.0f);
        }
        break;
    case BpNodeKind::AnimPlayUpperBody:
        if (ctx.animator) {
            const auto sl = static_cast<AnimSlot>(std::clamp(node.param_int, 0, static_cast<i32>(kAnimSlotCount) - 1));
            ctx.animator->trigger_upper_body_action(sl, std::max(0.0f, node.param_float),
                                                    node.param_float2 > 0.05f ? node.param_float2 : 1.0f);
        }
        break;
    case BpNodeKind::AnimCrossfadeState:
        if (ctx.animator) {
            const std::string st = eval_string_input(node, 1, ctx, node.param_str);
            ctx.animator->transition_to_state(st, node.param_float);
        }
        break;
    case BpNodeKind::AnimSetPlayRate:
        if (ctx.state) {
            ctx.state->anim_play_rate = std::clamp(eval_float_input(node, 1, ctx, node.param_float), 0.1f, 4.0f);
        }
        break;
    case BpNodeKind::AnimSetAimWeight:
        if (ctx.state) {
            ctx.state->aim_offset_weight = std::clamp(eval_float_input(node, 1, ctx, node.param_float), 0.0f, 1.0f);
        }
        break;

    // ---- Audio & FX ----
    case BpNodeKind::AudioPlayCue:
        if (ctx.audio_events && ctx.state) {
            PawnAudioEvent ev;
            ev.cue = static_cast<PawnAudioCue>(
                std::clamp(node.param_int, 0, static_cast<i32>(kPawnAudioCueCount) - 1));
            ev.surface = ctx.state->current_surface;
            ev.position = ctx.state->feet_pos + Vec3{0.0f, 1.2f, 0.0f};
            ev.volume = std::clamp(eval_float_input(node, 1, ctx, node.param_float), 0.0f, 2.0f);
            ctx.audio_events->push_back(std::move(ev));
        }
        break;
    case BpNodeKind::AudioPlayCustomWav:
        if (ctx.audio_events && ctx.state) {
            PawnAudioEvent ev;
            ev.cue = PawnAudioCue::Custom0;
            ev.position = ctx.state->feet_pos + Vec3{0.0f, 1.2f, 0.0f};
            ev.volume = std::clamp(node.param_float, 0.0f, 2.0f);
            ev.custom_wav_path = eval_string_input(node, 1, ctx, node.param_str);
            ctx.audio_events->push_back(std::move(ev));
        }
        break;
    case BpNodeKind::FxMuzzleFlash:
        if (ctx.action_events && ctx.state) {
            PawnActionEvent ae;
            ae.kind = PawnActionEvent::Kind::SpawnMuzzleFlash;
            ae.origin = ctx.state->camera.position;
            ae.direction = ctx.state->camera.forward;
            ctx.action_events->push_back(std::move(ae));
        }
        break;
    case BpNodeKind::DebugPrintLog: {
        const std::string msg = eval_string_input(node, 1, ctx, node.param_str);
        debug_log_.push_back(msg);
        if (debug_log_.size() > 64) {
            debug_log_.erase(debug_log_.begin());
        }
        if (ctx.action_events) {
            PawnActionEvent ae;
            ae.kind = PawnActionEvent::Kind::DebugLog;
            ae.message = msg;
            ctx.action_events->push_back(std::move(ae));
        }
        break;
    }

    // ---- Variables ----
    case BpNodeKind::VarSetBool: {
        const bool v = eval_bool_input(node, 1, ctx, node.param_bool);
        set_bool_var(node.param_str, v);
        break;
    }
    case BpNodeKind::VarSetFloat: {
        const f32 v = eval_float_input(node, 1, ctx, node.param_float);
        set_float_var(node.param_str, v);
        break;
    }

    // ---- Locomotion ----
    case BpNodeKind::LocoSetStrafeMode:
        if (ctx.move_cfg) {
            ctx.move_cfg->tps_rotation = eval_bool_input(node, 1, ctx, node.param_bool) ? RotationPolicy::StrafeToCamera
                                                                                         : RotationPolicy::OrientToMovement;
        }
        break;
    case BpNodeKind::LocoSetTurnInPlace:
        if (ctx.move_cfg) {
            ctx.move_cfg->tps_turn_in_place = eval_bool_input(node, 1, ctx, node.param_bool);
            ctx.move_cfg->turn_in_place_threshold_deg =
                std::clamp(eval_float_input(node, 2, ctx, node.param_float), 20.0f, 170.0f);
        }
        break;
    case BpNodeKind::AnimSetMotionAssist:
        if (ctx.animator) {
            ctx.animator->secondary_motion = eval_bool_input(node, 1, ctx, node.param_bool);
            ctx.animator->secondary_strength = std::clamp(eval_float_input(node, 2, ctx, node.param_float), 0.0f, 2.0f);
        }
        break;
    case BpNodeKind::AnimRecoilKick:
        if (ctx.animator) {
            ctx.animator->trigger_recoil_kick(eval_float_input(node, 1, ctx, node.param_float));
        }
        break;

    // ---- UI & HUD ----
    case BpNodeKind::UiShowPanel:
    case BpNodeKind::UiHidePanel:
        if (ctx.action_events && !node.param_str.empty()) {
            PawnActionEvent ae;
            ae.kind = node.kind == BpNodeKind::UiShowPanel ? PawnActionEvent::Kind::UiShowPanel
                                                            : PawnActionEvent::Kind::UiHidePanel;
            ae.message = node.param_str;
            ctx.action_events->push_back(std::move(ae));
        }
        break;
    case BpNodeKind::UiNotify:
        if (ctx.action_events && !node.param_str.empty()) {
            PawnActionEvent ae;
            ae.kind = PawnActionEvent::Kind::UiNotify;
            ae.message = node.param_str;
            ae.scalar = std::clamp(eval_float_input(node, 1, ctx, node.param_float), 0.3f, 30.0f);
            ctx.action_events->push_back(std::move(ae));
        }
        break;
    case BpNodeKind::UiSetImage:
        if (ctx.action_events && !node.param_str.empty()) {
            PawnActionEvent ae;
            ae.kind = PawnActionEvent::Kind::UiSetImage;
            ae.message = node.param_str;
            ctx.action_events->push_back(std::move(ae));
        }
        break;
    case BpNodeKind::UiWorldMarker:
        if (ctx.action_events) {
            PawnActionEvent ae;
            ae.kind = PawnActionEvent::Kind::UiWorldMarker;
            ae.origin = ctx.state ? (ctx.state->feet_pos + Vec3{0.0f, 2.05f, 0.0f}) : Vec3{0.0f, 2.0f, 0.0f};
            ae.direction = {node.param_bool ? 1.0f : 0.0f, 0.0f, 0.0f};
            ae.scalar = eval_float_input(node, 1, ctx, node.param_float);
            ae.message = node.param_str;
            ctx.action_events->push_back(std::move(ae));
        }
        break;
    case BpNodeKind::SendSignal:
        if (ctx.action_events && !node.param_str.empty()) {
            PawnActionEvent ae;
            ae.kind = PawnActionEvent::Kind::SendSignal;
            ae.message = node.param_str;
            ae.scalar = eval_float_input(node, 1, ctx, node.param_float);
            ae.origin = ctx.state ? ctx.state->feet_pos : Vec3{0.0f, 0.0f, 0.0f};
            ctx.action_events->push_back(std::move(ae));
        }
        break;
    case BpNodeKind::TriggerExplosion:
        if (ctx.action_events) {
            PawnActionEvent ae;
            ae.kind = PawnActionEvent::Kind::TriggerExplosion;
            const Vec3 fwd = ctx.state ? Vec3{std::cos(ctx.state->look_yaw), 0.0f, std::sin(ctx.state->look_yaw)} : Vec3{0.0f, 0.0f, -1.0f};
            ae.origin = ctx.state ? (ctx.state->feet_pos + fwd * 4.5f + Vec3{0.0f, 0.6f, 0.0f}) : Vec3{0.0f, 0.6f, 0.0f};
            ae.scalar = std::max(0.2f, eval_float_input(node, 1, ctx, node.param_float));
            f32 preset_idx = -1.0f;
            if (!node.param_str.empty() && node.param_str[0] >= '0' && node.param_str[0] <= '7') {
                preset_idx = static_cast<f32>(node.param_str[0] - '0');
            }
            ae.direction = {std::max(1.5f, node.param_float2), preset_idx, 0.0f};
            ae.message = node.param_str;
            ctx.action_events->push_back(std::move(ae));
        }
        break;
    default:
        break;
    }

    // Default single Exec output flow (pin 0)
    if (!node.outputs.empty() && node.outputs[0].type == BpPinType::Exec) {
        execute_from_output_pin(node.id, 0, ctx, step_budget);
    }
}

// ============================================================================
// Blueprint Graph JSON Serialization
// ============================================================================

std::string PawnBlueprintGraph::to_json() const {
    std::ostringstream ss;
    ss << "{\n";
    ss << "  \"graph_name\": \"" << json_escape(graph_name) << "\",\n";
    ss << "  \"enabled\": " << (enabled ? "true" : "false") << ",\n";
    ss << "  \"nodes\": [\n";
    for (usize i = 0; i < nodes_.size(); ++i) {
        const BpNode& n = nodes_[i];
        ss << "    {\"id\":" << n.id
           << ",\"kind\":" << static_cast<int>(n.kind)
           << ",\"x\":" << n.pos.x << ",\"y\":" << n.pos.y
           << ",\"pf\":" << n.param_float
           << ",\"pf2\":" << n.param_float2
           << ",\"pi\":" << n.param_int
           << ",\"pb\":" << (n.param_bool ? "true" : "false")
           << ",\"vx\":" << n.param_vec3.x << ",\"vy\":" << n.param_vec3.y << ",\"vz\":" << n.param_vec3.z
           << ",\"ps\":\"" << json_escape(n.param_str) << "\""
           << ",\"title\":\"" << json_escape(n.custom_title) << "\"}";
        if (i + 1 < nodes_.size()) ss << ",";
        ss << "\n";
    }
    ss << "  ],\n";
    ss << "  \"wires\": [\n";
    for (usize i = 0; i < wires_.size(); ++i) {
        const BpWire& w = wires_[i];
        ss << "    {\"fn\":" << w.from_node << ",\"fp\":" << w.from_pin
           << ",\"tn\":" << w.to_node << ",\"tp\":" << w.to_pin << "}";
        if (i + 1 < wires_.size()) ss << ",";
        ss << "\n";
    }
    ss << "  ]\n";
    ss << "}";
    return ss.str();
}

bool PawnBlueprintGraph::from_json(std::string_view json_text) {
    clear();
    read_json_string(json_text, "graph_name", graph_name);
    read_json_bool(json_text, "enabled", enabled);

    // Parse nodes array
    usize p = 0;
    if (find_key_pos(json_text, "nodes", p)) {
        std::string_view arr;
        if (extract_bracket_block(json_text, p, '[', ']', arr)) {
            usize cur = 1;
            while (cur < arr.size()) {
                const usize ob = arr.find('{', cur);
                if (ob == std::string_view::npos) break;
                std::string_view obj;
                if (!extract_bracket_block(arr, ob, '{', '}', obj)) break;
                cur = ob + obj.size();

                i32 id = 0, kind_i = 0;
                if (!read_json_int(obj, "id", id) || !read_json_int(obj, "kind", kind_i)) continue;
                if (kind_i < 0 || kind_i >= static_cast<i32>(BpNodeKind::Count)) continue;
                BpNode n;
                n.id = static_cast<u32>(std::max(1, id));
                n.kind = static_cast<BpNodeKind>(kind_i);
                populate_pins_for_kind(n);
                read_json_float(obj, "x", n.pos.x);
                read_json_float(obj, "y", n.pos.y);
                read_json_float(obj, "pf", n.param_float);
                read_json_float(obj, "pf2", n.param_float2);
                read_json_int(obj, "pi", n.param_int);
                read_json_bool(obj, "pb", n.param_bool);
                read_json_float(obj, "vx", n.param_vec3.x);
                read_json_float(obj, "vy", n.param_vec3.y);
                read_json_float(obj, "vz", n.param_vec3.z);
                read_json_string(obj, "ps", n.param_str);
                read_json_string(obj, "title", n.custom_title);
                next_node_id_ = std::max(next_node_id_, n.id + 1);
                nodes_.push_back(std::move(n));
            }
        }
    }

    // Parse wires array
    if (find_key_pos(json_text, "wires", p)) {
        std::string_view arr;
        if (extract_bracket_block(json_text, p, '[', ']', arr)) {
            usize cur = 1;
            while (cur < arr.size()) {
                const usize ob = arr.find('{', cur);
                if (ob == std::string_view::npos) break;
                std::string_view obj;
                if (!extract_bracket_block(arr, ob, '{', '}', obj)) break;
                cur = ob + obj.size();

                i32 fn = 0, fp = 0, tn = 0, tp = 0;
                if (read_json_int(obj, "fn", fn) && read_json_int(obj, "fp", fp) &&
                    read_json_int(obj, "tn", tn) && read_json_int(obj, "tp", tp)) {
                    if (connect(static_cast<u32>(fn), fp, static_cast<u32>(tn), tp) == 0u) {
                        const std::string why = why_cannot_connect(static_cast<u32>(fn), fp, static_cast<u32>(tn), tp);
                        load_issues_.push_back("A wire in the file was dropped (node " + std::to_string(fn) + " -> node " +
                                               std::to_string(tn) + "): " + (why.empty() ? "duplicate wire" : why));
                    }
                }
            }
        }
    }
    return !nodes_.empty();
}

// ============================================================================
// Type rules, smart wiring & validation ("Problems")
// ============================================================================

namespace {

[[nodiscard]] bool has_pin_of(const std::vector<BpPin>& pins, BpPinType t) noexcept {
    for (const BpPin& p : pins) if (p.type == t) return true;
    return false;
}
[[nodiscard]] std::string node_label(const BpNode& n) {
    return n.custom_title.empty() ? std::string(blueprint_node_title(n.kind)) : n.custom_title;
}
// Nodes that stop an exec chain from re-entering itself in the same frame.
[[nodiscard]] bool breaks_loops(BpNodeKind k) noexcept {
    return k == BpNodeKind::FlowDelay || k == BpNodeKind::FlowCooldown || k == BpNodeKind::FlowDoOnce;
}

} // namespace

BpNode PawnBlueprintGraph::make_prototype(BpNodeKind kind) {
    BpNode n;
    n.kind = kind;
    populate_pins_for_kind(n);
    return n;
}

std::string PawnBlueprintGraph::why_cannot_connect(u32 from_node, i32 from_pin, u32 to_node, i32 to_pin) const {
    const BpNode* fn = find_node(from_node);
    const BpNode* tn = find_node(to_node);
    if (!fn || !tn) return "that node no longer exists";
    if (from_node == to_node) return "a node can't be wired into itself";
    if (from_pin < 0 || static_cast<usize>(from_pin) >= fn->outputs.size() ||
        to_pin < 0 || static_cast<usize>(to_pin) >= tn->inputs.size()) {
        return "that pin doesn't exist on this node";
    }
    const BpPinType ft = fn->outputs[static_cast<usize>(from_pin)].type;
    const BpPinType tt = tn->inputs[static_cast<usize>(to_pin)].type;
    if (bp_pins_compatible(ft, tt)) return {};
    if (ft == BpPinType::Exec) return "an Exec wire says WHEN to run - plug it into a white Exec pin";
    if (tt == BpPinType::Exec) return "this Exec pin needs an Exec wire (white), not a value";
    return std::string(to_string(ft)) + " can't plug into " + to_string(tt);
}

std::vector<BpNodeMatch> PawnBlueprintGraph::nodes_accepting(BpPinType from_type) {
    std::vector<BpNodeMatch> exact, converted;
    for (u8 k = 0; k < static_cast<u8>(BpNodeKind::Count); ++k) {
        const BpNode proto = make_prototype(static_cast<BpNodeKind>(k));
        i32 conv_pin = -1;
        bool found = false;
        for (i32 i = 0; i < static_cast<i32>(proto.inputs.size()); ++i) {
            const BpPinType t = proto.inputs[static_cast<usize>(i)].type;
            if (t == from_type) { exact.push_back({proto.kind, i, false}); found = true; break; }
            if (conv_pin < 0 && bp_pins_compatible(from_type, t)) conv_pin = i;
        }
        if (!found && conv_pin >= 0) converted.push_back({proto.kind, conv_pin, true});
    }
    exact.insert(exact.end(), converted.begin(), converted.end());
    return exact;
}

std::vector<BpIssue> PawnBlueprintGraph::validate() const {
    std::vector<BpIssue> out;
    auto add = [&](BpIssueLevel lv, u32 node, u32 wire, BpIssueFix fix, std::string msg) {
        out.push_back({lv, node, wire, fix, std::move(msg)});
    };

    std::unordered_map<u32, usize> index;
    index.reserve(nodes_.size());
    for (usize i = 0; i < nodes_.size(); ++i) index[nodes_[i].id] = i;
    auto node_of = [&](u32 id) -> const BpNode* {
        const auto it = index.find(id);
        return it == index.end() ? nullptr : &nodes_[it->second];
    };

    // 1) Wires: broken or mismatched. Remember the valid exec edges for the next checks.
    std::unordered_map<u32, std::vector<const BpWire*>> exec_out;  // node -> exec wires leaving it
    std::unordered_map<u32, int> exec_in_count, data_out_count;
    for (const BpWire& w : wires_) {
        const BpNode* fn = node_of(w.from_node);
        const BpNode* tn = node_of(w.to_node);
        const bool pins_ok = fn && tn && w.from_pin >= 0 && static_cast<usize>(w.from_pin) < fn->outputs.size() &&
                             w.to_pin >= 0 && static_cast<usize>(w.to_pin) < tn->inputs.size();
        if (!pins_ok) {
            add(BpIssueLevel::Error, fn ? fn->id : (tn ? tn->id : 0u), w.id, BpIssueFix::RemoveWire,
                "Broken wire: one end points to a node or pin that no longer exists.");
            continue;
        }
        const BpPinType ft = fn->outputs[static_cast<usize>(w.from_pin)].type;
        const BpPinType tt = tn->inputs[static_cast<usize>(w.to_pin)].type;
        if (!bp_pins_compatible(ft, tt)) {
            add(BpIssueLevel::Error, tn->id, w.id, BpIssueFix::RemoveWire,
                std::string("Wrong wire: ") + to_string(ft) + " can't plug into " + to_string(tt) + ". Remove it.");
            continue;
        }
        if (ft == BpPinType::Exec) {
            exec_out[fn->id].push_back(&w);
            ++exec_in_count[tn->id];
        } else {
            ++data_out_count[fn->id];
        }
    }

    // 2) Reachability: what actually runs, starting from every Event.
    std::unordered_map<u32, bool> reached;
    std::vector<u32> stack;
    for (const BpNode& n : nodes_) {
        if (blueprint_node_category(n.kind) == BpNodeCategory::Event) { reached[n.id] = true; stack.push_back(n.id); }
    }
    while (!stack.empty()) {
        const u32 id = stack.back();
        stack.pop_back();
        const auto it = exec_out.find(id);
        if (it == exec_out.end()) continue;
        for (const BpWire* w : it->second) {
            if (!reached[w->to_node]) { reached[w->to_node] = true; stack.push_back(w->to_node); }
        }
    }

    // 3) Per-node checks.
    std::unordered_map<std::string, int> set_bool, set_float;
    for (const BpNode& n : nodes_) {
        if (n.kind == BpNodeKind::VarSetBool) ++set_bool[n.param_str];
        if (n.kind == BpNodeKind::VarSetFloat) ++set_float[n.param_str];
    }
    auto input_wired = [&](const BpNode& n, i32 pin) {
        for (const BpWire& w : wires_) if (w.to_node == n.id && w.to_pin == pin) return true;
        return false;
    };
    for (const BpNode& n : nodes_) {
        const std::string lbl = node_label(n);
        const bool is_event = blueprint_node_category(n.kind) == BpNodeCategory::Event;
        const bool exec_in = has_pin_of(n.inputs, BpPinType::Exec);
        const bool exec_any = exec_in || has_pin_of(n.outputs, BpPinType::Exec);

        if (is_event) {
            if (exec_out.find(n.id) == exec_out.end()) {
                add(BpIssueLevel::Info, n.id, 0, BpIssueFix::None,
                    "\"" + lbl + "\" does nothing yet. Drag from its Exec pin into empty space to add an action.");
            }
        } else if (exec_in) {
            if (exec_in_count[n.id] == 0) {
                add(BpIssueLevel::Warning, n.id, 0, BpIssueFix::DeleteNode,
                    "\"" + lbl + "\" never runs: nothing is wired into its Exec input. Connect an Event (red node) to it.");
            } else if (!reached[n.id]) {
                add(BpIssueLevel::Warning, n.id, 0, BpIssueFix::DeleteNode,
                    "\"" + lbl + "\" never runs: the chain it is on doesn't start from an Event.");
            }
        } else if (!exec_any && data_out_count[n.id] == 0) {
            add(BpIssueLevel::Warning, n.id, 0, BpIssueFix::DeleteNode,
                "\"" + lbl + "\" is unused: its value isn't plugged into anything.");
        }

        switch (n.kind) {
        case BpNodeKind::VarSetBool: case BpNodeKind::VarGetBool:
        case BpNodeKind::VarSetFloat: case BpNodeKind::VarGetFloat:
            if (n.param_str.empty()) {
                add(BpIssueLevel::Error, n.id, 0, BpIssueFix::None, "This variable has no name. Give it one in Details.");
            } else if (n.kind == BpNodeKind::VarGetBool && set_bool.find(n.param_str) == set_bool.end()) {
                add(BpIssueLevel::Warning, n.id, 0, BpIssueFix::None,
                    "Reads \"" + n.param_str + "\" but no Set Bool node ever writes it, so it is always its default.");
            } else if (n.kind == BpNodeKind::VarGetFloat && set_float.find(n.param_str) == set_float.end()) {
                add(BpIssueLevel::Warning, n.id, 0, BpIssueFix::None,
                    "Reads \"" + n.param_str + "\" but no Set Float node ever writes it, so it is always its default.");
            }
            break;
        case BpNodeKind::UiShowPanel:
        case BpNodeKind::UiHidePanel:
            if (n.param_str.empty()) {
                add(BpIssueLevel::Error, n.id, 0, BpIssueFix::None,
                    "No panel name. Type the data-nova-panel name from your HUD html in Details.");
            }
            break;
        case BpNodeKind::EventOnUiCommand:
            if (n.param_str.empty()) {
                add(BpIssueLevel::Error, n.id, 0, BpIssueFix::None,
                    "No command name. A button with data-nova-cmd=\"bp:Name\" fires the node named Name.");
            }
            break;
        case BpNodeKind::SendSignal:
        case BpNodeKind::EventOnSignal:
            if (n.param_str.empty()) {
                add(BpIssueLevel::Error, n.id, 0, BpIssueFix::None,
                    "No signal name. Actor rules use the same name (When On Signal / Emit Signal to Player).");
            }
            break;
        case BpNodeKind::AudioPlayCustomWav:
            if (n.param_str.empty() && !input_wired(n, 1)) {
                add(BpIssueLevel::Warning, n.id, 0, BpIssueFix::None, "No sound file chosen. Pick a .wav in Details.");
            }
            break;
        case BpNodeKind::DebugPrintLog:
            if (n.param_str.empty() && !input_wired(n, 1)) {
                add(BpIssueLevel::Info, n.id, 0, BpIssueFix::None, "Prints an empty message.");
            }
            break;
        default:
            break;
        }
    }

    // 4) Endless loops: an exec chain that feeds back into itself with no Delay / Cooldown / DoOnce on the way.
    {
        std::unordered_map<u32, u8> color; // 0 white, 1 on stack, 2 done
        std::vector<u32> path;
        struct Frame { u32 id; usize next; };
        std::vector<Frame> st;
        for (const BpNode& root : nodes_) {
            if (color[root.id] != 0) continue;
            st.push_back({root.id, 0});
            color[root.id] = 1;
            path.push_back(root.id);
            while (!st.empty()) {
                Frame& f = st.back();
                const auto it = exec_out.find(f.id);
                if (it == exec_out.end() || f.next >= it->second.size()) {
                    color[f.id] = 2;
                    path.pop_back();
                    st.pop_back();
                    continue;
                }
                const BpWire* w = it->second[f.next++];
                const u8 c = color[w->to_node];
                if (c == 0) {
                    color[w->to_node] = 1;
                    path.push_back(w->to_node);
                    st.push_back({w->to_node, 0});
                } else if (c == 1) {
                    bool broken = false;
                    for (usize i = path.size(); i-- > 0;) {
                        const BpNode* pn = node_of(path[i]);
                        if (pn && breaks_loops(pn->kind)) { broken = true; break; }
                        if (path[i] == w->to_node) break;
                    }
                    if (!broken) {
                        add(BpIssueLevel::Error, w->from_node, w->id, BpIssueFix::RemoveWire,
                            "Endless loop: this wire sends the chain back into itself with no Delay. "
                            "It is cut off after 256 steps - add a Delay or remove the wire.");
                    }
                }
            }
        }
    }

    for (const std::string& li : load_issues_) add(BpIssueLevel::Warning, 0, 0, BpIssueFix::None, li);

    std::stable_sort(out.begin(), out.end(),
                     [](const BpIssue& a, const BpIssue& b) { return static_cast<int>(a.level) > static_cast<int>(b.level); });
    return out;
}

bool PawnBlueprintGraph::apply_fix(const BpIssue& issue) {
    switch (issue.fix) {
    case BpIssueFix::DeleteNode: return issue.node_id != 0 && remove_node(issue.node_id);
    case BpIssueFix::RemoveWire: return issue.wire_id != 0 && disconnect(issue.wire_id);
    default:                     return false;
    }
}

} // namespace nova::gameplay
