#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::gameplay::actor :: Event Graph (Event -> Condition/Delay -> Command)
//  Clean, deterministic rule graph shared between Visual Graph Editor & Runtime.
//
//  Asset/runtime split: ActorGraph is pure authored data (rules). All per-session state
//  (fired one-shots, pending delays) lives in ActorGraphRuntime, owned by whoever executes
//  the graph (Play session, Actor Studio simulator) — never by the asset.
// =====================================================================================

#include "nova/gameplay/actor/actor_events.hpp"

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace nova::gameplay::actor {

// Level variables (SetVar / AddVar, Var conditions): one number per name, shared by every actor in the level.
// A name that was never set reads as 0.
using ActorVarMap = std::map<std::string, f32, std::less<>>;
[[nodiscard]] inline f32 actor_var(const ActorVarMap* vars, std::string_view name) noexcept {
    if (vars == nullptr) return 0.0f;
    const auto it = vars->find(name);
    return it == vars->end() ? 0.0f : it->second;
}

// Optional test a rule makes before it fires: Event -> Condition -> Delay -> Command.
enum class ActorCondition : u8 {
    None,
    ValueAbove,   // incoming event value >  condition_value (e.g. OnDamaged amount)
    ValueBelow,   // incoming event value <  condition_value
    HealthBelow,  // actor health <  condition_value % of max
    HealthAbove,  // actor health >= condition_value % of max
    IsOpen,
    IsClosed,
    IsLocked,
    IsUnlocked,
    Chance,       // passes condition_value % of the time
    VarAbove,     // level variable condition_var >  condition_value   (appended: names are what files store)
    VarBelow,     // level variable condition_var <  condition_value
    VarEquals,    // level variable condition_var == condition_value
    Count
};

[[nodiscard]] const char* actor_condition_name(ActorCondition c) noexcept;       // file name, e.g. "health_below"
[[nodiscard]] ActorCondition actor_condition_from_name(std::string_view name) noexcept; // None when unknown
[[nodiscard]] const char* actor_condition_label(ActorCondition c) noexcept;      // UI, e.g. "Health <"
[[nodiscard]] bool actor_condition_uses_value(ActorCondition c) noexcept;
[[nodiscard]] bool actor_condition_uses_var(ActorCondition c) noexcept;   // reads a level variable by name
// Short text for the canvas, e.g. "health < 30%", "value > 10", "is open", "chance 25%", "keys >= 3".
[[nodiscard]] std::string actor_condition_text(ActorCondition c, f32 value, std::string_view var = {});
struct ActorGraphRule;
// Both conditions of a rule, e.g. "keys > 2 AND health < 30%" (empty when it has none).
[[nodiscard]] std::string actor_rule_condition_text(const ActorGraphRule& r);

// What state conditions read about the actor when a rule is evaluated: the scene entity in Play, editable
// defaults in the Actor Studio simulator.
struct ActorStateSnapshot {
    f32 health_frac = 1.0f; // health / max health, 0..1
    bool is_open = false;
    bool is_locked = false;
    const ActorVarMap* vars = nullptr; // level variables (null = all read 0)
};

struct ActorGraphRule {
    u32 id = 0u;
    ActorEvent trigger = ActorEvent::None;
    std::string filter_tag{};        // Optional: only fire if incoming event.tag matches
    f32 delay_sec = 0.0f;            // Optional timed delay before emitting command
    bool one_shot = false;           // Fire at most once per Play session
    ActorCommand command = ActorCommand::None;
    std::string command_arg_str{};   // e.g. sound slot "explode", clip "Open", signal name
    f32 command_arg_num = 0.0f;
    u8 target_slot = 0u;             // 0 = self, 1 = external Wire #1, 2 = external Wire #2
    ActorCondition condition = ActorCondition::None;
    f32 condition_value = 0.0f;      // threshold / percent, see ActorCondition
    std::string condition_var{};     // level variable read by VarAbove / VarBelow / VarEquals
    bool timer_repeat = false;       // StartTimer: repeat every command_arg_num seconds
    // Optional second condition (Phase F.2), joined to the first with AND (default) or OR.
    ActorCondition condition2 = ActorCondition::None;
    f32 condition2_value = 0.0f;
    std::string condition2_var{};
    bool condition_or = false;
    // Visual canvas coordinates (for Actor Studio Graph tab)
    f32 node_x = 0.0f;
    f32 node_y = 0.0f;
};

struct PendingDelayedCommand {
    f32 time_left = 0.0f;
    u32 rule_id = 0u;
    ActorCommandMessage msg{};
};

class ActorGraph;

// ---- Visual canvas layout (Actor Studio Graph tab) ----
// A rule's (node_x, node_y) is the top-left of its Command node, in unscaled canvas units. Event nodes
// are not stored: there is one per distinct trigger, placed kGraphEventGap to the left of its rules.
inline constexpr f32 kGraphEventColumnX = 40.0f;
inline constexpr f32 kGraphCommandColumnX = 320.0f;
inline constexpr f32 kGraphEventGap = kGraphCommandColumnX - kGraphEventColumnX;
inline constexpr f32 kGraphRowStep = 86.0f;     // vertical distance between Command nodes in one group
inline constexpr f32 kGraphGroupGap = 34.0f;    // extra space between trigger groups
inline constexpr f32 kGraphOverlapEps = 8.0f;   // two Command nodes closer than this are "on top of each other"

// Per-session execution state for one ActorGraph. Cheap to create; reset on Play start/stop.
class ActorGraphRuntime {
public:
    // Evaluates all rules matching `ev`. Immediate commands are appended to `out_immediate`;
    // delayed commands are queued and emitted via `step_delays`. `state` feeds state conditions (health,
    // open, locked); null = ActorStateSnapshot defaults. A rule whose condition fails does not fire and does
    // not use up its one-shot.
    void on_event(const ActorGraph& graph, const ActorEventMessage& ev, u64 wire_guid_1, u64 wire_guid_2,
                  std::vector<ActorCommandMessage>& out_immediate, const ActorStateSnapshot* state = nullptr);

    // True when `r`'s condition passes for `ev` / `state` (Chance draws from this runtime's generator).
    [[nodiscard]] bool condition_passes(const ActorGraphRule& r, const ActorEventMessage& ev,
                                        const ActorStateSnapshot& state) noexcept;
    // One condition on its own (Chance draws from this runtime's generator).
    [[nodiscard]] bool test_condition(ActorCondition c, f32 value, std::string_view var, const ActorEventMessage& ev,
                                      const ActorStateSnapshot& state) noexcept;

    void step_delays(f32 dt, std::vector<ActorCommandMessage>& out_ready);

    void reset() noexcept;

    // Ids of the rules that fired (passed trigger, tag, one-shot and condition) in the last on_event call.
    [[nodiscard]] const std::vector<u32>& last_fired_rules() const noexcept { return last_fired_; }

    [[nodiscard]] bool has_pending_delays() const noexcept { return !pending_.empty(); }
    [[nodiscard]] f32 next_delay_remaining() const noexcept;
    [[nodiscard]] usize pending_count() const noexcept { return pending_.size(); }

private:
    static constexpr u32 kChanceSeed = 0x9E3779B9u;
    std::vector<u32> fired_one_shots_;
    std::vector<PendingDelayedCommand> pending_;
    std::vector<u32> last_fired_;
    u32 chance_state_ = kChanceSeed; // deterministic per session: reset() re-seeds
};

class ActorGraph {
public:
    std::vector<ActorGraphRule> rules;

    ActorGraph() = default;
    // Copies carry authored rules only; runtime state never travels with the asset.
    ActorGraph(const ActorGraph& o) : rules(o.rules) {}
    ActorGraph& operator=(const ActorGraph& o) {
        if (this != &o) { rules = o.rules; legacy_runtime_.reset(); }
        return *this;
    }
    ActorGraph(ActorGraph&& o) noexcept : rules(std::move(o.rules)) {}
    ActorGraph& operator=(ActorGraph&& o) noexcept {
        if (this != &o) { rules = std::move(o.rules); legacy_runtime_.reset(); }
        return *this;
    }

    // New rule id = max(existing id) + 1, so ids stay unique after load / manual edits.
    u32 add_rule(ActorEvent trigger, ActorCommand cmd, std::string arg_str = {},
                 f32 arg_num = 0.0f, f32 delay_sec = 0.0f, u8 target_slot = 0u, bool one_shot = false);

    // Re-assigns ids that are 0 or duplicated (files written before ids were made unique).
    // Returns the number of rules whose id changed.
    usize normalize_rule_ids();

    [[nodiscard]] u32 next_rule_id() const noexcept;

    [[nodiscard]] ActorGraphRule* find_rule(u32 id) noexcept;
    [[nodiscard]] const ActorGraphRule* find_rule(u32 id) const noexcept;

    // Canvas layout: one column of Event nodes, one of Command nodes, rules grouped by trigger in
    // order of first appearance. Rule order and ids are untouched. Returns the number of rules moved.
    usize auto_layout();

    // True when two Command nodes sit on top of each other (files and templates from before the
    // visual canvas stored a single stacked column) — the Studio lays such graphs out on open.
    [[nodiscard]] bool has_overlapping_nodes() const noexcept;

    // Distinct triggers in order of first appearance (one Event node each on the canvas).
    [[nodiscard]] std::vector<ActorEvent> triggers_in_use() const;

    // ---- Legacy convenience API (pre-ActorGraphRuntime). Executes against an internal runtime that
    //      is excluded from copies/serialization. New code should own an ActorGraphRuntime instead.
    void on_event(const ActorEventMessage& ev, u64 wire_guid_1, u64 wire_guid_2,
                  std::vector<ActorCommandMessage>& out_immediate) {
        legacy_runtime_.on_event(*this, ev, wire_guid_1, wire_guid_2, out_immediate);
    }
    void step_delays(f32 dt, std::vector<ActorCommandMessage>& out_ready) { legacy_runtime_.step_delays(dt, out_ready); }
    void reset_runtime() noexcept { legacy_runtime_.reset(); }
    [[nodiscard]] bool has_pending_delays() const noexcept { return legacy_runtime_.has_pending_delays(); }
    [[nodiscard]] f32 next_delay_remaining() const noexcept { return legacy_runtime_.next_delay_remaining(); }

private:
    ActorGraphRuntime legacy_runtime_{};
};

} // namespace nova::gameplay::actor
