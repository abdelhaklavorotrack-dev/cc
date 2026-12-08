#pragma once

// Runs ActorAsset event graphs on the EventBus. This replaces hand-written per-role logic
// (step_smart_actors in Studio) with data: an actor reacts to "nova.event.<Name>" events addressed to it and
// answers with "nova.cmd.<Name>" events that runtime systems (physics, audio, VFX, UI, Studio bridge) execute.
//
//  - Assets are shared and immutable (shared_ptr<const ActorAsset>); per-instance state lives in an
//    ActorGraphRuntime owned here. Copying, saving or hot-swapping an asset never carries runtime state.
//  - EmitSignal is routed by the runtime itself: it becomes "nova.event.OnSignal" (tag = signal name) on the
//    target, so actor-to-actor chains go through the bus (deferred, bounded by EventBus::dispatch waves).
//  - Instances are keyed by PersistentId (CraftEntity::guid) in an ordered map: deterministic order, and no
//    reference survives a despawn.
//  - The runtime must be destroyed before its EventBus.

#include "nova/gameplay/actor/actor_asset.hpp"
#include "nova/world/component_registry.hpp"
#include "nova/world/event_bus.hpp"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace nova::world {

[[nodiscard]] TypeKey actor_event_key(gameplay::actor::ActorEvent ev);
[[nodiscard]] TypeKey actor_command_key(gameplay::actor::ActorCommand cmd);
[[nodiscard]] gameplay::actor::ActorEvent actor_event_from_key(TypeKey key) noexcept;
[[nodiscard]] gameplay::actor::ActorCommand actor_command_from_key(TypeKey key) noexcept;

// Registers the 12 built-in actor components ("nova.Visual" ... "nova.Script") with their editable fields.
// file_tag matches the "comp" value written by serialize_actor_json.
void register_builtin_actor_components(ComponentRegistry& reg);

// ---- Event Wiring (Inspector "Link Target" sender -> action on up to two targets, optional delay) ----------
// The editor's per-instance wiring is expressed as graph rules so it runs on the bus like any authored rule.
// A sender "fires its wire" by receiving OnSignal with tag kWireSignalTag (make_wire_trigger).
inline constexpr std::string_view kWireSignalTag = gameplay::actor::kInspectorWiringSignal;

struct WireSpec {
    gameplay::actor::ActorCommand command = gameplay::actor::ActorCommand::None;
    std::string arg{};          // command argument (e.g. "light" for a light toggle)
    f32 delay_sec = 0.0f;
    PersistentId target_1 = 0;
    PersistentId target_2 = 0;  // ignored when equal to target_1
    bool to_self = false;       // command addressed to the sender itself (e.g. area AlertAI)
};

// Asset holding only the wiring rules. Spawn it with wires (target_1, target_2).
[[nodiscard]] std::shared_ptr<const gameplay::actor::ActorAsset> make_wire_asset(const WireSpec& spec);
[[nodiscard]] Event make_wire_trigger(PersistentId sender);

// Play-session asset for one scene actor: its authored graph (Actor Studio) followed by its Inspector wiring
// rules, so one instance runs both. Authored rules keep their ids; wire rules get fresh ids after them.
// `wire` may be null (no wiring) and a wire with command None adds nothing.
[[nodiscard]] std::shared_ptr<const gameplay::actor::ActorAsset> make_play_asset(
    const gameplay::actor::ActorAsset& authored, const WireSpec* wire);

class ActorRuntime {
public:
    explicit ActorRuntime(EventBus& bus);
    ~ActorRuntime();
    ActorRuntime(const ActorRuntime&) = delete;
    ActorRuntime& operator=(const ActorRuntime&) = delete;

    // Spawning an existing id replaces its asset and resets its runtime state (hot reload).
    bool spawn(PersistentId id, std::shared_ptr<const gameplay::actor::ActorAsset> asset,
               PersistentId wire_1 = 0, PersistentId wire_2 = 0);
    bool despawn(PersistentId id);
    // Drops every instance, level variable and timer.
    void clear() noexcept {
        instances_.clear();
        vars_.clear();
        timers_.clear();
    }

    // Play start/stop: re-arms one-shot rules, drops pending delays and timers, resets level variables;
    // keeps instances.
    void reset_all() noexcept;

    // ---- Level logic (Phase F.1) ----
    // SetVar / AddVar commands write these; Var conditions read them; every change is broadcast to all actors
    // as OnVarChanged (tag = name, value = new value). Unset names read 0.
    [[nodiscard]] f32 var(std::string_view name) const noexcept { return gameplay::actor::actor_var(&vars_, name); }
    [[nodiscard]] const gameplay::actor::ActorVarMap& vars() const noexcept { return vars_; }
    void set_var(std::string_view name, f32 value);
    // Called after every variable change (SetVar / AddVar / set_var), e.g. to mirror them into Lua.
    using VarListener = std::function<void(std::string_view name, f32 value)>;
    void set_var_listener(VarListener l) { var_listener_ = std::move(l); }
    // StartTimer / StopTimer. A timer belongs to one actor and fires OnTimer (tag = name) on it.
    [[nodiscard]] usize timer_count() const noexcept { return timers_.size(); }
    [[nodiscard]] bool has_timer(PersistentId owner, std::string_view name) const noexcept;
    struct TimerSnapshot {
        PersistentId owner = 0;
        std::string name{};
        f32 period = 0.0f;
        f32 left = 0.0f;
        bool repeat = false;
    };
    [[nodiscard]] std::vector<TimerSnapshot> timer_snapshots() const;

    // ---- Logic Debugger Hooks (Breakpoints & Live Rule/Event Trace) ----
    struct RuleTrace {
        PersistentId actor_id = 0;
        u32 rule_id = 0u;
        gameplay::actor::ActorEvent trigger = gameplay::actor::ActorEvent::None;
        gameplay::actor::ActorCommand command = gameplay::actor::ActorCommand::None;
        std::string tag{};
        f32 value = 0.0f;
        bool hit_breakpoint = false;
    };
    using TraceListener = std::function<void(const RuleTrace&)>;
    void set_trace_listener(TraceListener l) { trace_listener_ = std::move(l); }
    void set_breakpoint(PersistentId actor_id, u32 rule_id, bool enabled);
    [[nodiscard]] bool has_breakpoint(PersistentId actor_id, u32 rule_id) const noexcept;
    void clear_breakpoints() noexcept { breakpoints_.clear(); }
    [[nodiscard]] const std::vector<std::pair<PersistentId, u32>>& breakpoints() const noexcept { return breakpoints_; }

    // Advances delayed rules and publishes the commands that became ready. Call once per fixed step, then
    // EventBus::dispatch().
    void tick(f32 dt);

    // Supplies an actor's state to rule conditions (health, open, locked). Return false when the id is
    // unknown: conditions then see ActorStateSnapshot defaults. Without a query, defaults are used too.
    using StateQuery = std::function<bool(PersistentId, gameplay::actor::ActorStateSnapshot&)>;
    void set_state_query(StateQuery q) { state_query_ = std::move(q); }

    [[nodiscard]] bool has(PersistentId id) const noexcept { return instances_.contains(id); }
    [[nodiscard]] usize instance_count() const noexcept { return instances_.size(); }
    [[nodiscard]] usize pending_delays(PersistentId id) const noexcept;

    // Publishes `ev` (with tag / value / pos) to every running instance, each addressed to itself, from `source`.
    // Used for world-wide signals such as the player's "player.jump". Returns how many were published.
    usize broadcast(gameplay::actor::ActorEvent ev, std::string_view tag, f32 value = 0.0f,
                    const math::Vec3& pos = {0.0f, 0.0f, 0.0f}, PersistentId source = 0);

private:
    struct Instance {
        std::shared_ptr<const gameplay::actor::ActorAsset> asset;
        gameplay::actor::ActorGraphRuntime runtime{};
        PersistentId wire_1 = 0;
        PersistentId wire_2 = 0;
    };

    void on_event(const Event& e);
    void emit(PersistentId self, const std::vector<gameplay::actor::ActorCommandMessage>& cmds);

    EventBus& bus_;
    SubscriptionId sub_ = 0;
    std::map<PersistentId, Instance> instances_;
    std::vector<gameplay::actor::ActorCommandMessage> scratch_;
    StateQuery state_query_{};
    VarListener var_listener_{};
    TraceListener trace_listener_{};
    std::vector<std::pair<PersistentId, u32>> breakpoints_{};
    struct Timer {
        PersistentId owner = 0;
        std::string name{};
        f32 period = 0.0f;
        f32 left = 0.0f;
        bool repeat = false;
    };
    gameplay::actor::ActorVarMap vars_{};
    std::vector<Timer> timers_{};
    // Runs the level-logic commands (vars, timers) here; false = an ordinary command for the bus.
    bool run_logic_command(PersistentId target, const gameplay::actor::ActorCommandMessage& c);
};

} // namespace nova::world
