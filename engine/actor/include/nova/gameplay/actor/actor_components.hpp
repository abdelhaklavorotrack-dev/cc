#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::gameplay::actor :: Composable Component Catalog (12 Components)
//  Every Actor is assembled from optional components — never rigid hardcoded types.
//  Actor Studio dynamically shows tabs ONLY for components present on the Actor.
// =====================================================================================

#include "nova/core/types.hpp"
#include "nova/math/math.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace nova::gameplay::actor {

enum class MotionMode : u8 {
    Hinge = 0, // Rotate around local Y hinge
    Slide,     // Translate along local X
    Lift,      // Translate vertically along Y (Elevator)
    Spin,      // Continuous spin + hover (Pickup / Fan)
};

struct VisualPart {
    std::string name{};
    std::string mesh_tag{};       // Built-in procedural tag or "source" for .glb/.gltf
    std::string source_path{};    // Relative path to .glb/.gltf
    std::string material_path{};  // Optional .nova.mat.json
    math::Vec3 local_pos{0.0f, 0.0f, 0.0f};
    math::Vec3 local_rot_deg{0.0f, 0.0f, 0.0f};
    math::Vec3 local_scale{1.0f, 1.0f, 1.0f};
    bool is_light = false;
    math::Vec3 light_color{1.0f, 0.85f, 0.65f};
    f32 light_intensity = 6.0f;
    f32 light_range = 6.0f;
};

struct VisualComponent {
    std::vector<VisualPart> parts;
    bool casts_shadow = true;
    bool visible_in_play = true;  // false for editor-only proxies (TriggerZone / Guard spawn marker)
};

struct PhysicsComponent {
    bool has_collider = true;
    u8 body_type = 0;             // 0 = Static, 1 = Kinematic, 2 = Dynamic
    u8 shape = 0;                 // 0 = Box, 1 = Sphere, 2 = Capsule
    u8 material_preset = 1;       // Concrete / Wood / Steel ...
    f32 mass = 0.0f;
};

struct HealthComponent {
    f32 max_health = 100.0f;
    bool destructible = true;
    bool explosive = false;
    f32 blast_radius = 8.0f;
    f32 blast_tnt_kg = 5.0f;
};

struct MotionComponent {
    MotionMode mode = MotionMode::Hinge;
    f32 open_amount = 95.0f;      // deg for Hinge, meters for Slide / Lift
    f32 open_speed = 3.4f;
    bool start_open = false;
};

struct InteractionComponent {
    bool interactable = true;
    std::string prompt = "Interact";
    f32 trigger_radius = 2.8f;
    bool auto_trigger = false;
    bool locked = false;
    bool one_shot = false;
    f32 pickup_heal = 0.0f;       // > 0 turns proximity touch into a Medkit pickup (+HP)
    f32 respawn_sec = 10.0f;
};

struct AnimatorComponent {
    std::string manifest_path{};
    std::string default_clip = "Idle";
    bool armed_by_default = false;
};

struct RagdollComponent {
    bool activate_on_death = true;
    f32 muscle_strength = 0.35f;
    f32 recover_after_sec = 0.0f; // 0 = stays ragdolled until respawn
};

struct AudioSlot {
    std::string slot;             // e.g. "hit", "open", "close", "explode", "alert", "pickup"
    std::string asset_path;       // Relative .wav/.ogg path or built-in synth key
    f32 volume = 1.0f;
    f32 pitch = 1.0f;
    std::string bus;              // mixer bus: "" / "sfx" (default), "music", "voice", "ambient", "ui"
};

struct AudioComponent {
    std::vector<AudioSlot> slots;
};

// Slot by name (exact match), or nullptr.
[[nodiscard]] inline const AudioSlot* find_audio_slot(const AudioComponent& a, std::string_view slot) noexcept {
    for (const auto& s : a.slots) if (s.slot == slot) return &s;
    return nullptr;
}

// True when AudioSlot::asset_path names a sound file to play (".wav" or ".ogg", any case); anything else is a
// built-in synth key such as "boom_tnt".
[[nodiscard]] inline bool is_audio_file_path(std::string_view path) noexcept {
    if (path.size() < 5) return false;
    const std::string_view ext = path.substr(path.size() - 4);
    auto is_ext = [&](std::string_view want) {
        for (usize i = 0; i < 4; ++i) {
            if (std::tolower(static_cast<unsigned char>(ext[i])) != want[i]) return false;
        }
        return true;
    };
    return is_ext(".wav") || is_ext(".ogg");
}

// Slots named "loop" or "*_loop" play looping until StopSound (or the end of Play).
[[nodiscard]] inline bool audio_slot_loops(std::string_view slot) noexcept {
    return slot == "loop" || (slot.size() > 5 && slot.substr(slot.size() - 5) == "_loop");
}

struct VfxSlot {
    std::string slot;             // e.g. "hit", "blast", "debris", "dust"
    std::string preset;           // a kVfxPresetNames entry, e.g. "crack_burst", "tnt_plume"
    f32 scale = 1.0f;
};

struct VfxComponent {
    std::vector<VfxSlot> slots;
};

// Built-in effects a VfxSlot can name. PlayFX(slot) spawns the slot's preset at the actor in Play.
enum class VfxPreset : u8 { CrackBurst, TntPlume, DebrisBurst, GroundSlam, DustPuff, Count };

inline constexpr std::array<std::string_view, static_cast<usize>(VfxPreset::Count)> kVfxPresetNames{
    "crack_burst", "tnt_plume", "debris_burst", "ground_slam", "dust_puff"};

[[nodiscard]] inline std::string_view vfx_preset_name(VfxPreset p) noexcept {
    const auto i = static_cast<usize>(p);
    return i < kVfxPresetNames.size() ? kVfxPresetNames[i] : std::string_view{};
}

// Preset by name; "debris" is accepted for "debris_burst". VfxPreset::Count when unknown.
[[nodiscard]] inline VfxPreset vfx_preset_from_name(std::string_view name) noexcept {
    for (usize i = 0; i < kVfxPresetNames.size(); ++i) {
        if (kVfxPresetNames[i] == name) return static_cast<VfxPreset>(i);
    }
    if (name == "debris") return VfxPreset::DebrisBurst;
    return VfxPreset::Count;
}

// Slot by name (exact match), or nullptr.
[[nodiscard]] inline const VfxSlot* find_vfx_slot(const VfxComponent& v, std::string_view slot) noexcept {
    for (const auto& s : v.slots) if (s.slot == slot) return &s;
    return nullptr;
}

struct UiWidgetComponent {
    bool show_interact_prompt = true;
    bool show_health_bar = true;
    bool show_alert_badge = false;
    std::string world_label{};
};

// Parts of a UI Widget the graph shows / hides by name (the ShowWidget / HideWidget argument).
enum class ActorWidget : u8 { Prompt, HealthBar, AlertBadge, Label, Count };

// "prompt"/"interact", "hp"/"health", "alert"/"badge", "label"/"text"; ActorWidget::Count when unknown.
[[nodiscard]] inline ActorWidget actor_widget_from_name(std::string_view n) noexcept {
    if (n == "prompt" || n == "interact") return ActorWidget::Prompt;
    if (n == "hp" || n == "health") return ActorWidget::HealthBar;
    if (n == "alert" || n == "badge") return ActorWidget::AlertBadge;
    if (n == "label" || n == "text") return ActorWidget::Label;
    return ActorWidget::Count;
}

// An actor's widgets during Play: starts from its UiWidgetComponent, then ShowWidget / HideWidget /
// SetUiText change it. The HP bar still appears only once the actor is damaged, the alert badge only
// while it is alerted.
struct ActorWidgetState {
    std::array<bool, static_cast<usize>(ActorWidget::Count)> shown{};
    std::string label{};

    [[nodiscard]] static ActorWidgetState from(const UiWidgetComponent& u) {
        ActorWidgetState s{};
        s.shown = {u.show_interact_prompt, u.show_health_bar, u.show_alert_badge, !u.world_label.empty()};
        s.label = u.world_label;
        return s;
    }
    [[nodiscard]] bool is_shown(ActorWidget w) const noexcept {
        const auto i = static_cast<usize>(w);
        return i < shown.size() && shown[i];
    }
    // Empty name = every widget. False (and no change) for an unknown name.
    bool set_shown(std::string_view name, bool on) noexcept {
        if (name.empty()) {
            shown.fill(on);
            return true;
        }
        const ActorWidget w = actor_widget_from_name(name);
        if (w == ActorWidget::Count) return false;
        shown[static_cast<usize>(w)] = on;
        return true;
    }
    // SetUiText: replaces the label and shows it (an empty text hides it).
    void set_text(std::string_view text) {
        label = std::string(text);
        shown[static_cast<usize>(ActorWidget::Label)] = !label.empty();
    }
};

// Phase G: how the guard an Enemy Guard actor spawns thinks. Copied into gameplay::AiConfig at spawn.
enum class AiPatrolMode : u8 {
    Wander = 0, // random points inside patrol_radius around where it stands
    Path,       // walks patrol_points in order (loop or back and forth)
    Stand,      // holds its post and looks around
};

[[nodiscard]] inline const char* patrol_mode_name(AiPatrolMode m) noexcept {
    switch (m) {
    case AiPatrolMode::Path:  return "path";
    case AiPatrolMode::Stand: return "stand";
    default:                  return "wander";
    }
}
[[nodiscard]] inline AiPatrolMode patrol_mode_from_name(std::string_view s) noexcept {
    if (s == "path") return AiPatrolMode::Path;
    if (s == "stand") return AiPatrolMode::Stand;
    return AiPatrolMode::Wander;
}

inline constexpr usize kMaxPatrolPoints = 32;

// "x,y,z;x,y,z" (3 decimals). Points are offsets from the actor's position.
[[nodiscard]] inline std::string patrol_points_to_text(const std::vector<math::Vec3>& pts) {
    std::string out;
    char buf[96];
    for (usize i = 0; i < pts.size() && i < kMaxPatrolPoints; ++i) {
        const int n = std::snprintf(buf, sizeof(buf), "%s%.3f,%.3f,%.3f", i ? ";" : "", static_cast<double>(pts[i].x),
                                    static_cast<double>(pts[i].y), static_cast<double>(pts[i].z));
        if (n > 0) out.append(buf, static_cast<usize>(std::min(n, static_cast<int>(sizeof(buf)) - 1)));
    }
    return out;
}
[[nodiscard]] inline std::vector<math::Vec3> patrol_points_from_text(std::string_view text) {
    std::vector<math::Vec3> out;
    const std::string s(text);
    const char* p = s.c_str();
    while (*p != '\0' && out.size() < kMaxPatrolPoints) {
        f32 v[3] = {0.0f, 0.0f, 0.0f};
        bool ok = true;
        for (int k = 0; k < 3; ++k) {
            char* end = nullptr;
            v[k] = std::strtof(p, &end);
            if (end == p) { ok = false; break; }
            p = end;
            if (k < 2) {
                if (*p != ',') { ok = false; break; }
                ++p;
            }
        }
        if (!ok) break;
        out.push_back({v[0], v[1], v[2]});
        if (*p != ';') break;
        ++p;
    }
    return out;
}

struct AiBrainSettings {
    // Perception
    f32 vision_range = 34.0f;   // m
    f32 vision_fov_deg = 125.0f;
    f32 hearing_radius = 30.0f; // gunshots
    f32 reaction_time = 0.45f;  // seen -> first shot
    // Combat
    f32 health = 100.0f;
    f32 damage = 9.0f;
    f32 fire_range = 28.0f;
    f32 accuracy_deg = 1.8f;    // best spread once settled on a target (lower = deadlier)
    f32 search_time = 6.0f;
    f32 memory_time = 3.5f;
    // Patrol
    AiPatrolMode patrol_mode = AiPatrolMode::Wander;
    f32 patrol_radius = 12.0f;
    f32 patrol_wait = 2.0f;     // pause at each point (s)
    bool patrol_loop = true;    // false: back and forth
    std::vector<math::Vec3> patrol_points{};
    // Flee
    bool flee = false;
    f32 flee_health = 0.25f;    // runs away below this fraction of health

    bool operator==(const AiBrainSettings&) const = default;
};

// One-line form for the level file and prefabs: "vis=34 fov=125 ... mode=path loop=1 pts=x,y,z;x,y,z".
// Unknown or missing keys keep their current values.
[[nodiscard]] inline std::string ai_brain_to_text(const AiBrainSettings& b) {
    char buf[384];
    const int n = std::snprintf(buf, sizeof(buf),
        "vis=%.2f fov=%.2f hear=%.2f react=%.3f hp=%.2f dmg=%.2f frng=%.2f acc=%.3f srch=%.2f mem=%.2f "
        "mode=%s prad=%.2f wait=%.2f loop=%d flee=%d fleehp=%.3f",
        static_cast<double>(b.vision_range), static_cast<double>(b.vision_fov_deg), static_cast<double>(b.hearing_radius),
        static_cast<double>(b.reaction_time), static_cast<double>(b.health), static_cast<double>(b.damage),
        static_cast<double>(b.fire_range), static_cast<double>(b.accuracy_deg), static_cast<double>(b.search_time),
        static_cast<double>(b.memory_time), patrol_mode_name(b.patrol_mode), static_cast<double>(b.patrol_radius),
        static_cast<double>(b.patrol_wait), b.patrol_loop ? 1 : 0, b.flee ? 1 : 0, static_cast<double>(b.flee_health));
    std::string out(buf, static_cast<usize>(std::clamp(n, 0, static_cast<int>(sizeof(buf)) - 1)));
    if (!b.patrol_points.empty()) out += " pts=" + patrol_points_to_text(b.patrol_points);
    return out;
}
inline void ai_brain_from_text(std::string_view text, AiBrainSettings& b) {
    b.patrol_points.clear(); // written only when there are some
    usize i = 0;
    while (i < text.size()) {
        while (i < text.size() && text[i] == ' ') ++i;
        const usize start = i;
        while (i < text.size() && text[i] != ' ') ++i;
        const std::string_view tok = text.substr(start, i - start);
        const usize eq = tok.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view k = tok.substr(0, eq);
        const std::string v(tok.substr(eq + 1));
        const f32 f = std::strtof(v.c_str(), nullptr);
        if (k == "vis") b.vision_range = f;
        else if (k == "fov") b.vision_fov_deg = f;
        else if (k == "hear") b.hearing_radius = f;
        else if (k == "react") b.reaction_time = f;
        else if (k == "hp") b.health = f;
        else if (k == "dmg") b.damage = f;
        else if (k == "frng") b.fire_range = f;
        else if (k == "acc") b.accuracy_deg = f;
        else if (k == "srch") b.search_time = f;
        else if (k == "mem") b.memory_time = f;
        else if (k == "mode") b.patrol_mode = patrol_mode_from_name(v);
        else if (k == "prad") b.patrol_radius = f;
        else if (k == "wait") b.patrol_wait = f;
        else if (k == "loop") b.patrol_loop = f != 0.0f;
        else if (k == "flee") b.flee = f != 0.0f;
        else if (k == "fleehp") b.flee_health = f;
        else if (k == "pts") b.patrol_points = patrol_points_from_text(v);
    }
}

struct AiComponent {
    bool spawn_guard_on_play = false;
    bool cover_slot = false;
    bool vaultable = false;
    bool sensor_cone = false;
    f32 scan_arc_deg = 60.0f;
    f32 scan_range = 15.0f;
    f32 scan_speed = 1.2f;
    std::string pawn_asset{}; // .nova.pawn.json (relative to Assets) the guard spawns as; empty = default character
    AiBrainSettings brain{};
};

struct ScriptComponent {
    std::string script_path{};
    bool enabled = true;
    bool run_in_editor = false;
};

} // namespace nova::gameplay::actor
