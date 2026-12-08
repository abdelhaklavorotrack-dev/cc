#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::gameplay::actor :: Unified Event & Command Contract
//  Every component, visual Graph node, Lua callback, and inter-Actor signal speaks
//  this single canonical vocabulary. Adding a new component never requires touching
//  unrelated systems.
// =====================================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <string>
#include <string_view>

namespace nova::gameplay::actor {

enum class ActorEvent : u16 {
    None = 0,
    OnSpawn,
    OnHit,
    OnSleep,
    OnDamaged,
    OnDeath,
    OnMoveStart,
    OnMoveEnd,
    OnInteract,
    OnEnter,
    OnExit,
    OnPickup,
    OnAnimNotify,
    OnStateEnter,
    OnRagdollStart,
    OnGetUp,
    OnSoundEnd,
    OnUiButton,
    OnSpotted,
    OnAlert,
    OnSignal,
    OnTimer,        // a StartTimer of this actor ran out (tag = timer name); appended: names are what files store
    OnVarChanged,   // a level variable changed (tag = variable name, value = new value); sent to every actor
    Count,
};

enum class ActorCommand : u16 {
    None = 0,
    SetVisible,
    SwapMesh,
    Impulse,
    Damage,
    Heal,
    Detonate,
    Open,
    Close,
    Toggle,
    Lock,
    Unlock,
    UnlockAndOpen,
    LockAndClose,
    PlayClip,
    SetAnimParam,
    StartRagdoll,
    RecoverRagdoll,
    PlaySound,
    StopSound,
    PlayFX,
    ShowWidget,
    HideWidget,
    SetUiText,
    AlertAI,
    SpawnAmbushAI,
    EmitSignal,
    SpawnAI,        // spawn this actor's AI pawn quietly (no alert); appended: names are what files store
    // Level logic (Phase F.1), run by the actor runtime itself (no scene system needed):
    SetVar,         // level variable arg_str = arg_num
    AddVar,         // level variable arg_str += arg_num (negative subtracts)
    StartTimer,     // timer arg_str on the target fires OnTimer after arg_num s (repeat: every arg_num s); restarts
    StopTimer,      // stops timer arg_str on the target (empty = all of its timers)
    // Phase F.2 (host-executed):
    Teleport,       // moves the target (actor / Player) to the scene actor named arg_str (empty = the sender)
    Destroy,        // removes the target from the level for the rest of Play (hidden, no collider, rules stop)
    SpawnActor,     // copies the scene actor named arg_str to the target's position (the copy runs its rules)
    RunLua,         // calls function arg_str ("fn" or "fn:text") in the target's Lua script: fn(self, text or value)
    // Phase H (host-executed game flow; the target does not matter):
    SetCheckpoint,  // the player respawns here: at the actor named arg_str (empty = the sender)
    LoadLevel,      // switches to scene arg_str (e.g. "Level2" or "Scenes/Level2.nscene")
    WinGame,        // ends the game as won; arg_str = message
    LoseGame,       // ends the game as lost; arg_str = message
    SaveGame,       // saves the game to slot arg_str (empty = "auto")
    LoadGame,       // loads slot arg_str (empty = "auto")
    // Phase I.1 (host-executed music on the Music bus; the target does not matter):
    PlayMusic,      // plays .wav/.ogg arg_str looping (empty = the level's music); crossfade arg_num s (0 = 1.5 s)
    StopMusic,      // fades the music out over arg_num s (0 = 1.5 s)
    Count,
};

// Signal name that fires an actor's Inspector Event Wiring (Link Target + Action + Delay). A graph rule
// "EmitSignal nova.wire" on self hands the decision "now" to the wiring the level designer set in the Inspector,
// so one template graph serves every Link Action instead of hard-coding one.
inline constexpr std::string_view kInspectorWiringSignal = "nova.wire";

// The player pawn as an actor address. A rule with target_slot kTargetSlotPlayer sends its command to
// kPlayerActorGuid; the host (Studio / game) runs it on the pawn: Damage, Heal, Impulse, PlaySound (a pawn
// audio cue name such as "hurt"), PlayFX (a VFX preset name), EmitSignal (fires the pawn Blueprint
// "On Signal" node with that name). Scene guids never take this value.
inline constexpr u64 kPlayerActorGuid = 0xFFFF'FFFF'FFFF'FF01ull;
inline constexpr u8 kTargetSlotPlayer = 3u;

// OnSignal tags the player broadcasts to every running actor graph (rule: When On Signal, tag "player.jump").
inline constexpr std::string_view kPlayerSignalJump = "player.jump";
inline constexpr std::string_view kPlayerSignalLand = "player.land";
inline constexpr std::string_view kPlayerSignalFire = "player.fire";
inline constexpr std::string_view kPlayerSignalReload = "player.reload";
inline constexpr std::string_view kPlayerSignalInteract = "player.interact";
inline constexpr std::string_view kPlayerSignalHurt = "player.hurt";     // value = damage taken
inline constexpr std::string_view kPlayerSignalDeath = "player.death";
inline constexpr std::string_view kPlayerSignalRespawn = "player.respawn";

struct ActorEventMessage {
    ActorEvent event = ActorEvent::None;
    std::string tag{};           // Optional sub-tag (e.g. anim notify name, UI button id, signal name)
    f32 value = 0.0f;            // Optional numeric payload (e.g. damage amount, heal amount)
    math::Vec3 world_pos{0.0f, 0.0f, 0.0f};
    math::Vec3 world_dir{0.0f, 0.0f, 0.0f};
};

struct ActorCommandMessage {
    ActorCommand command = ActorCommand::None;
    std::string arg_str{};       // Optional slot/clip/widget/text argument
    f32 arg_num = 0.0f;          // Optional numeric argument (e.g. damage, radius, impulse)
    u64 target_guid = 0u;        // 0 = self, non-zero = external linked Actor GUID
    bool repeat = false;         // StartTimer: fire every arg_num seconds until StopTimer
};

[[nodiscard]] inline const char* actor_event_name(ActorEvent ev) noexcept {
    switch (ev) {
        case ActorEvent::OnSpawn:        return "OnSpawn";
        case ActorEvent::OnHit:          return "OnHit";
        case ActorEvent::OnSleep:        return "OnSleep";
        case ActorEvent::OnDamaged:      return "OnDamaged";
        case ActorEvent::OnDeath:        return "OnDeath";
        case ActorEvent::OnMoveStart:    return "OnMoveStart";
        case ActorEvent::OnMoveEnd:      return "OnMoveEnd";
        case ActorEvent::OnInteract:     return "OnInteract";
        case ActorEvent::OnEnter:        return "OnEnter";
        case ActorEvent::OnExit:         return "OnExit";
        case ActorEvent::OnPickup:       return "OnPickup";
        case ActorEvent::OnAnimNotify:   return "OnAnimNotify";
        case ActorEvent::OnStateEnter:   return "OnStateEnter";
        case ActorEvent::OnRagdollStart: return "OnRagdollStart";
        case ActorEvent::OnGetUp:        return "OnGetUp";
        case ActorEvent::OnSoundEnd:     return "OnSoundEnd";
        case ActorEvent::OnUiButton:     return "OnUiButton";
        case ActorEvent::OnSpotted:      return "OnSpotted";
        case ActorEvent::OnAlert:        return "OnAlert";
        case ActorEvent::OnSignal:       return "OnSignal";
        case ActorEvent::OnTimer:        return "OnTimer";
        case ActorEvent::OnVarChanged:   return "OnVarChanged";
        default:                         return "None";
    }
}

[[nodiscard]] inline const char* actor_command_name(ActorCommand cmd) noexcept {
    switch (cmd) {
        case ActorCommand::SetVisible:     return "SetVisible";
        case ActorCommand::SwapMesh:       return "SwapMesh";
        case ActorCommand::Impulse:        return "Impulse";
        case ActorCommand::Damage:         return "Damage";
        case ActorCommand::Heal:           return "Heal";
        case ActorCommand::Detonate:       return "Detonate";
        case ActorCommand::Open:           return "Open";
        case ActorCommand::Close:          return "Close";
        case ActorCommand::Toggle:         return "Toggle";
        case ActorCommand::Lock:           return "Lock";
        case ActorCommand::Unlock:         return "Unlock";
        case ActorCommand::UnlockAndOpen:  return "UnlockAndOpen";
        case ActorCommand::LockAndClose:   return "LockAndClose";
        case ActorCommand::PlayClip:       return "PlayClip";
        case ActorCommand::SetAnimParam:   return "SetAnimParam";
        case ActorCommand::StartRagdoll:   return "StartRagdoll";
        case ActorCommand::RecoverRagdoll: return "RecoverRagdoll";
        case ActorCommand::PlaySound:      return "PlaySound";
        case ActorCommand::StopSound:      return "StopSound";
        case ActorCommand::PlayFX:         return "PlayFX";
        case ActorCommand::ShowWidget:     return "ShowWidget";
        case ActorCommand::HideWidget:     return "HideWidget";
        case ActorCommand::SetUiText:      return "SetUiText";
        case ActorCommand::AlertAI:        return "AlertAI";
        case ActorCommand::SpawnAmbushAI:  return "SpawnAmbushAI";
        case ActorCommand::EmitSignal:     return "EmitSignal";
        case ActorCommand::SpawnAI:        return "SpawnAI";
        case ActorCommand::SetVar:         return "SetVar";
        case ActorCommand::AddVar:         return "AddVar";
        case ActorCommand::StartTimer:     return "StartTimer";
        case ActorCommand::StopTimer:      return "StopTimer";
        case ActorCommand::Teleport:       return "Teleport";
        case ActorCommand::Destroy:        return "Destroy";
        case ActorCommand::SpawnActor:     return "SpawnActor";
        case ActorCommand::RunLua:         return "RunLua";
        case ActorCommand::SetCheckpoint:  return "SetCheckpoint";
        case ActorCommand::LoadLevel:      return "LoadLevel";
        case ActorCommand::WinGame:        return "WinGame";
        case ActorCommand::LoseGame:       return "LoseGame";
        case ActorCommand::SaveGame:       return "SaveGame";
        case ActorCommand::LoadGame:       return "LoadGame";
        case ActorCommand::PlayMusic:      return "PlayMusic";
        case ActorCommand::StopMusic:      return "StopMusic";
        default:                           return "None";
    }
}

[[nodiscard]] inline ActorEvent parse_actor_event(std::string_view name) noexcept {
    for (u16 i = 1; i < static_cast<u16>(ActorEvent::Count); ++i) {
        const auto ev = static_cast<ActorEvent>(i);
        if (name == actor_event_name(ev)) return ev;
    }
    return ActorEvent::None;
}

[[nodiscard]] inline ActorCommand parse_actor_command(std::string_view name) noexcept {
    for (u16 i = 1; i < static_cast<u16>(ActorCommand::Count); ++i) {
        const auto cmd = static_cast<ActorCommand>(i);
        if (name == actor_command_name(cmd)) return cmd;
    }
    return ActorCommand::None;
}

} // namespace nova::gameplay::actor
