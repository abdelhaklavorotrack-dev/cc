#include "nova/gameplay/actor/actor_graph.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <unordered_set>

namespace nova::gameplay::actor {

namespace {
struct ConditionInfo {
    const char* name;
    const char* label;
    bool uses_value;
};
constexpr std::array<ConditionInfo, static_cast<usize>(ActorCondition::Count)> kConditions{{
    {"none", "Always", false},
    {"value_above", "Value >", true},
    {"value_below", "Value <", true},
    {"health_below", "Health <", true},
    {"health_above", "Health >=", true},
    {"is_open", "Is Open", false},
    {"is_closed", "Is Closed", false},
    {"is_locked", "Is Locked", false},
    {"is_unlocked", "Is Unlocked", false},
    {"chance", "Chance %", true},
    {"var_above", "Var >", true},
    {"var_below", "Var <", true},
    {"var_equals", "Var =", true},
}};
const ConditionInfo& condition_info(ActorCondition c) noexcept {
    const auto i = static_cast<usize>(c);
    return kConditions[i < kConditions.size() ? i : 0u];
}
} // namespace

const char* actor_condition_name(ActorCondition c) noexcept { return condition_info(c).name; }
const char* actor_condition_label(ActorCondition c) noexcept { return condition_info(c).label; }
bool actor_condition_uses_value(ActorCondition c) noexcept { return condition_info(c).uses_value; }
bool actor_condition_uses_var(ActorCondition c) noexcept {
    return c == ActorCondition::VarAbove || c == ActorCondition::VarBelow || c == ActorCondition::VarEquals;
}

ActorCondition actor_condition_from_name(std::string_view name) noexcept {
    for (usize i = 0; i < kConditions.size(); ++i) {
        if (name == kConditions[i].name) return static_cast<ActorCondition>(i);
    }
    return ActorCondition::None;
}

std::string actor_condition_text(ActorCondition c, f32 v, std::string_view var) {
    const std::string_view vn = var.empty() ? std::string_view("var") : var;
    switch (c) {
        case ActorCondition::ValueAbove: return std::format("value > {:g}", v);
        case ActorCondition::ValueBelow: return std::format("value < {:g}", v);
        case ActorCondition::HealthBelow: return std::format("health < {:g}%", v);
        case ActorCondition::HealthAbove: return std::format("health >= {:g}%", v);
        case ActorCondition::IsOpen: return "is open";
        case ActorCondition::IsClosed: return "is closed";
        case ActorCondition::IsLocked: return "is locked";
        case ActorCondition::IsUnlocked: return "is unlocked";
        case ActorCondition::Chance: return std::format("chance {:g}%", v);
        case ActorCondition::VarAbove: return std::format("{} > {:g}", vn, v);
        case ActorCondition::VarBelow: return std::format("{} < {:g}", vn, v);
        case ActorCondition::VarEquals: return std::format("{} = {:g}", vn, v);
        default: return {};
    }
}

std::string actor_rule_condition_text(const ActorGraphRule& r) {
    const std::string a = actor_condition_text(r.condition, r.condition_value, r.condition_var);
    const std::string b = actor_condition_text(r.condition2, r.condition2_value, r.condition2_var);
    if (a.empty()) return b;
    if (b.empty()) return a;
    return a + (r.condition_or ? " OR " : " AND ") + b;
}

ActorGraphRule* ActorGraph::find_rule(u32 id) noexcept {
    for (auto& r : rules) if (r.id == id) return &r;
    return nullptr;
}

const ActorGraphRule* ActorGraph::find_rule(u32 id) const noexcept {
    for (const auto& r : rules) if (r.id == id) return &r;
    return nullptr;
}

std::vector<ActorEvent> ActorGraph::triggers_in_use() const {
    std::vector<ActorEvent> out;
    for (const auto& r : rules) {
        if (std::find(out.begin(), out.end(), r.trigger) == out.end()) out.push_back(r.trigger);
    }
    return out;
}

usize ActorGraph::auto_layout() {
    usize moved = 0u;
    f32 y = 30.0f;
    for (ActorEvent ev : triggers_in_use()) {
        for (auto& r : rules) {
            if (r.trigger != ev) continue;
            if (r.node_x != kGraphCommandColumnX || r.node_y != y) ++moved;
            r.node_x = kGraphCommandColumnX;
            r.node_y = y;
            y += kGraphRowStep;
        }
        y += kGraphGroupGap;
    }
    return moved;
}

bool ActorGraph::has_overlapping_nodes() const noexcept {
    for (usize i = 0; i < rules.size(); ++i) {
        for (usize j = i + 1u; j < rules.size(); ++j) {
            if (std::abs(rules[i].node_x - rules[j].node_x) < kGraphOverlapEps &&
                std::abs(rules[i].node_y - rules[j].node_y) < kGraphOverlapEps) {
                return true;
            }
        }
    }
    return false;
}

u32 ActorGraph::next_rule_id() const noexcept {
    u32 max_id = 0u;
    for (const auto& r : rules) max_id = std::max(max_id, r.id);
    return max_id + 1u;
}

u32 ActorGraph::add_rule(ActorEvent trigger, ActorCommand cmd, std::string arg_str,
                         f32 arg_num, f32 delay_sec, u8 target_slot, bool one_shot) {
    ActorGraphRule r{};
    r.id = next_rule_id();
    r.trigger = trigger;
    r.command = cmd;
    r.command_arg_str = std::move(arg_str);
    r.command_arg_num = arg_num;
    r.delay_sec = std::max(0.0f, delay_sec);
    r.target_slot = target_slot;
    r.one_shot = one_shot;
    const f32 idx_f = static_cast<f32>(rules.size());
    r.node_x = 40.0f;
    r.node_y = 30.0f + idx_f * 76.0f;
    rules.push_back(std::move(r));
    return rules.back().id;
}

usize ActorGraph::normalize_rule_ids() {
    std::unordered_set<u32> seen;
    seen.reserve(rules.size());
    u32 next = next_rule_id();
    usize changed = 0;
    for (auto& r : rules) {
        if (r.id == 0u || !seen.insert(r.id).second) {
            r.id = next++;
            seen.insert(r.id);
            ++changed;
        }
    }
    if (changed != 0) legacy_runtime_.reset();
    return changed;
}

bool ActorGraphRuntime::condition_passes(const ActorGraphRule& r, const ActorEventMessage& ev,
                                         const ActorStateSnapshot& s) noexcept {
    // Both are always evaluated (in order), so Chance draws stay deterministic whatever the first result.
    const bool a = test_condition(r.condition, r.condition_value, r.condition_var, ev, s);
    if (r.condition2 == ActorCondition::None) return a;
    const bool b = test_condition(r.condition2, r.condition2_value, r.condition2_var, ev, s);
    if (r.condition == ActorCondition::None) return b;
    return r.condition_or ? (a || b) : (a && b);
}

bool ActorGraphRuntime::test_condition(ActorCondition c, f32 v, std::string_view var, const ActorEventMessage& ev,
                                       const ActorStateSnapshot& s) noexcept {
    switch (c) {
        case ActorCondition::None: return true;
        case ActorCondition::ValueAbove: return ev.value > v;
        case ActorCondition::ValueBelow: return ev.value < v;
        case ActorCondition::HealthBelow: return s.health_frac * 100.0f < v;
        case ActorCondition::HealthAbove: return s.health_frac * 100.0f >= v;
        case ActorCondition::IsOpen: return s.is_open;
        case ActorCondition::IsClosed: return !s.is_open;
        case ActorCondition::IsLocked: return s.is_locked;
        case ActorCondition::IsUnlocked: return !s.is_locked;
        case ActorCondition::Chance: {
            // xorshift32: deterministic for a given session, so a replay fires the same rules.
            u32 x = chance_state_;
            x ^= x << 13u; x ^= x >> 17u; x ^= x << 5u;
            chance_state_ = x;
            const f32 roll = static_cast<f32>(x % 10000u) * 0.01f; // 0.00 .. 99.99
            return roll < v;
        }
        case ActorCondition::VarAbove: return actor_var(s.vars, var) > v;
        case ActorCondition::VarBelow: return actor_var(s.vars, var) < v;
        case ActorCondition::VarEquals: return std::abs(actor_var(s.vars, var) - v) < 1e-4f;
        default: return true;
    }
}

void ActorGraphRuntime::on_event(const ActorGraph& graph, const ActorEventMessage& ev, u64 wire_guid_1,
                                 u64 wire_guid_2, std::vector<ActorCommandMessage>& out_immediate,
                                 const ActorStateSnapshot* state) {
    last_fired_.clear();
    if (ev.event == ActorEvent::None) return;
    const ActorStateSnapshot no_state{};
    const ActorStateSnapshot& s = state ? *state : no_state;
    for (const auto& r : graph.rules) {
        if (r.trigger != ev.event) continue;
        if (!r.filter_tag.empty() && r.filter_tag != ev.tag) continue;
        if (r.one_shot &&
            std::find(fired_one_shots_.begin(), fired_one_shots_.end(), r.id) != fired_one_shots_.end()) {
            continue;
        }
        if (!condition_passes(r, ev, s)) continue;
        if (r.one_shot) fired_one_shots_.push_back(r.id);
        last_fired_.push_back(r.id);
        ActorCommandMessage msg{};
        msg.command = r.command;
        msg.arg_str = r.command_arg_str;
        msg.arg_num = r.command_arg_num;
        msg.repeat = r.timer_repeat;
        if (r.target_slot == 1u) msg.target_guid = wire_guid_1;
        else if (r.target_slot == 2u) msg.target_guid = wire_guid_2;
        else if (r.target_slot == kTargetSlotPlayer) msg.target_guid = kPlayerActorGuid;
        else msg.target_guid = 0u;

        if (r.delay_sec > 1e-4f) {
            pending_.push_back(PendingDelayedCommand{r.delay_sec, r.id, std::move(msg)});
        } else {
            out_immediate.push_back(std::move(msg));
        }
    }
}

void ActorGraphRuntime::step_delays(f32 dt, std::vector<ActorCommandMessage>& out_ready) {
    if (pending_.empty() || dt <= 0.0f) return;
    usize write = 0;
    for (usize i = 0; i < pending_.size(); ++i) {
        pending_[i].time_left -= dt;
        if (pending_[i].time_left <= 0.0f) {
            out_ready.push_back(std::move(pending_[i].msg));
        } else {
            if (write != i) pending_[write] = std::move(pending_[i]);
            ++write;
        }
    }
    pending_.resize(write);
}

void ActorGraphRuntime::reset() noexcept {
    fired_one_shots_.clear();
    pending_.clear();
    chance_state_ = kChanceSeed;
    last_fired_.clear();
}

f32 ActorGraphRuntime::next_delay_remaining() const noexcept {
    f32 best = 0.0f;
    for (const auto& p : pending_) {
        if (best <= 0.0f || p.time_left < best) best = p.time_left;
    }
    return best;
}

} // namespace nova::gameplay::actor
