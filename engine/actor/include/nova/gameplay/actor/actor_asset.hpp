#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::gameplay::actor :: Unified Actor Asset & Instance Overrides
//  Asset = Identity + Optional Components + Exposed Variables + Event Graph
//  Scene Instance = actor_path + Transform + Variable Overrides (zero bloat!)
// =====================================================================================

#include "nova/gameplay/actor/actor_components.hpp"
#include "nova/gameplay/actor/actor_graph.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nova::gameplay::actor {

enum class ActorVarType : u8 {
    Float = 0,
    Bool,
    String,
    Vec3,
};

struct ActorVariable {
    std::string name{};          // Canonical key (e.g. "max_health", "open_angle", "locked")
    std::string label{};         // Human label shown in Scene Inspector
    std::string unit{};          // e.g. "HP", "m", "deg", "kg", "s"
    ActorVarType type = ActorVarType::Float;
    f32 f_val = 0.0f;
    f32 f_min = 0.0f;
    f32 f_max = 100.0f;
    bool b_val = false;
    std::string s_val{};
    math::Vec3 v_val{0.0f, 0.0f, 0.0f};
    bool exposed = true;         // true = appears in compact Scene Inspector!
};

struct ActorAsset {
    std::string name = "NewActor";
    std::string category = "General";
    std::string tag = "Default";
    std::string template_id{};   // Optional starter template id

    // 12 Optional Composable Components (Actor Studio shows tabs ONLY for active ones!)
    std::optional<VisualComponent>      visual;
    std::optional<PhysicsComponent>     physics;
    std::optional<HealthComponent>      health;
    std::optional<MotionComponent>      motion;
    std::optional<InteractionComponent> interaction;
    std::optional<AnimatorComponent>    animator;
    std::optional<RagdollComponent>     ragdoll;
    std::optional<AudioComponent>       audio;
    std::optional<VfxComponent>         vfx;
    std::optional<UiWidgetComponent>    ui_widget;
    std::optional<AiComponent>          ai;
    std::optional<ScriptComponent>      script;

    std::vector<ActorVariable> variables;
    ActorGraph graph;

    // Round-trip safety: data this build does not understand (components from a newer build or a disabled
    // plugin, unknown top-level sections) is kept verbatim and written back on save, never dropped.
    std::vector<std::string> unknown_components;                     // raw JSON objects from "components"
    std::vector<std::pair<std::string, std::string>> unknown_fields; // top-level key -> raw JSON value
    u32 source_version = 0;                                          // "version" read from disk (0 = in-memory)

    [[nodiscard]] ActorVariable* find_var(std::string_view key) noexcept {
        for (auto& v : variables) if (v.name == key) return &v;
        return nullptr;
    }
    [[nodiscard]] const ActorVariable* find_var(std::string_view key) const noexcept {
        for (const auto& v : variables) if (v.name == key) return &v;
        return nullptr;
    }

    // Studio Tab Visibility Queries (tabs appear ONLY for present components!)
    [[nodiscard]] bool has_animator_tab() const noexcept { return animator.has_value(); }
    [[nodiscard]] bool has_physics_tab()  const noexcept { return physics.has_value() || ragdoll.has_value(); }
    [[nodiscard]] bool has_audio_fx_tab() const noexcept { return audio.has_value() || vfx.has_value(); }
    [[nodiscard]] bool has_ui_tab()       const noexcept { return ui_widget.has_value(); }
    [[nodiscard]] bool has_ai_tab()       const noexcept { return ai.has_value(); }

    [[nodiscard]] usize component_count() const noexcept {
        return static_cast<usize>(visual.has_value()) + static_cast<usize>(physics.has_value()) +
               static_cast<usize>(health.has_value()) + static_cast<usize>(motion.has_value()) +
               static_cast<usize>(interaction.has_value()) + static_cast<usize>(animator.has_value()) +
               static_cast<usize>(ragdoll.has_value()) + static_cast<usize>(audio.has_value()) +
               static_cast<usize>(vfx.has_value()) + static_cast<usize>(ui_widget.has_value()) +
               static_cast<usize>(ai.has_value()) + static_cast<usize>(script.has_value());
    }
};

struct ActorInstanceOverrides {
    std::string actor_path{};
    std::unordered_map<std::string, f32> float_overrides;
    std::unordered_map<std::string, bool> bool_overrides;
    std::unordered_map<std::string, std::string> string_overrides;

    void apply_to(ActorAsset& dst) const;
    [[nodiscard]] bool empty() const noexcept {
        return float_overrides.empty() && bool_overrides.empty() && string_overrides.empty();
    }
};

// Built-in Starter Templates (all 9 AAA Smart Actors built purely from composable components!)
[[nodiscard]] ActorAsset make_actor_template(std::string_view template_id);
[[nodiscard]] const std::vector<std::string_view>& builtin_actor_template_ids() noexcept;

} // namespace nova::gameplay::actor
