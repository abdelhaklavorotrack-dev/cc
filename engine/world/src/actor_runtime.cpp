#include "nova/world/actor_runtime.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace nova::world {

using gameplay::actor::ActorCommand;
using gameplay::actor::ActorCommandMessage;
using gameplay::actor::ActorEvent;
using gameplay::actor::ActorEventMessage;

namespace {

constexpr usize kEventCount = static_cast<usize>(ActorEvent::Count);
constexpr usize kCommandCount = static_cast<usize>(ActorCommand::Count);

const std::array<TypeKey, kEventCount>& event_keys() {
    static const std::array<TypeKey, kEventCount> keys = [] {
        std::array<TypeKey, kEventCount> k{};
        for (usize i = 1; i < kEventCount; ++i) {
            k[i] = TypeKey(std::string("nova.event.") + gameplay::actor::actor_event_name(static_cast<ActorEvent>(i)));
        }
        return k;
    }();
    return keys;
}

const std::array<TypeKey, kCommandCount>& command_keys() {
    static const std::array<TypeKey, kCommandCount> keys = [] {
        std::array<TypeKey, kCommandCount> k{};
        for (usize i = 1; i < kCommandCount; ++i) {
            k[i] = TypeKey(std::string("nova.cmd.") + gameplay::actor::actor_command_name(static_cast<ActorCommand>(i)));
        }
        return k;
    }();
    return keys;
}

FieldDesc f32_field(const char* name, const char* label, f32 lo, f32 hi, const char* unit = "") {
    return FieldDesc{name, label, FieldType::F32, lo, hi, unit};
}
FieldDesc bool_field(const char* name, const char* label) { return FieldDesc{name, label, FieldType::Bool}; }
FieldDesc int_field(const char* name, const char* label, f32 lo, f32 hi) {
    return FieldDesc{name, label, FieldType::Int, lo, hi};
}
FieldDesc str_field(const char* name, const char* label) { return FieldDesc{name, label, FieldType::String}; }

} // namespace

TypeKey actor_event_key(ActorEvent ev) {
    const auto i = static_cast<usize>(ev);
    return (i > 0 && i < kEventCount) ? event_keys()[i] : TypeKey{};
}

TypeKey actor_command_key(ActorCommand cmd) {
    const auto i = static_cast<usize>(cmd);
    return (i > 0 && i < kCommandCount) ? command_keys()[i] : TypeKey{};
}

ActorEvent actor_event_from_key(TypeKey key) noexcept {
    const auto& keys = event_keys();
    for (usize i = 1; i < kEventCount; ++i) if (keys[i] == key) return static_cast<ActorEvent>(i);
    return ActorEvent::None;
}

ActorCommand actor_command_from_key(TypeKey key) noexcept {
    const auto& keys = command_keys();
    for (usize i = 1; i < kCommandCount; ++i) if (keys[i] == key) return static_cast<ActorCommand>(i);
    return ActorCommand::None;
}

void register_builtin_actor_components(ComponentRegistry& reg) {
    auto add = [&reg](const char* name, const char* tag, const char* label, const char* category,
                      std::vector<FieldDesc> fields) {
        ComponentTypeInfo t{};
        t.name = name;
        t.file_tag = tag;
        t.label = label;
        t.category = category;
        t.fields = std::move(fields);
        (void)reg.register_type(std::move(t));
    };
    add("nova.Visual", "visual", "Visual", "Rendering",
        {bool_field("casts_shadow", "Casts Shadow"), bool_field("vis_play", "Visible In Play")});
    add("nova.Physics", "physics", "Physics", "Physics",
        {bool_field("col", "Collider"), int_field("body", "Body Type", 0, 2), int_field("shape", "Shape", 0, 2),
         int_field("pmat", "Material Preset", 0, 16), f32_field("mass", "Mass (0 = Auto)", 0, 1000, "kg")});
    add("nova.Health", "health", "Health", "Gameplay",
        {f32_field("max_hp", "Max Health", 1, 10000, "HP"), bool_field("destr", "Destructible"),
         bool_field("expl", "Explosive"), f32_field("br", "Blast Radius", 0, 50, "m"),
         f32_field("tnt", "Blast TNT", 0, 100, "kg")});
    add("nova.Motion", "motion", "Motion", "Gameplay",
        {int_field("mode", "Mode", 0, 3), f32_field("amt", "Open Amount", 0, 360),
         f32_field("spd", "Open Speed", 0, 20), bool_field("start_open", "Start Open")});
    add("nova.Interaction", "interaction", "Interaction", "Gameplay",
        {bool_field("inter", "Interactable"), str_field("prompt", "Prompt"),
         f32_field("rad", "Trigger Radius", 0, 50, "m"), bool_field("auto", "Auto Trigger"),
         bool_field("lock", "Locked"), bool_field("once", "One Shot"), f32_field("heal", "Pickup Heal", 0, 1000, "HP"),
         f32_field("respawn", "Respawn", 0, 600, "s")});
    add("nova.Animator", "animator", "Animator", "Animation",
        {str_field("manifest", "Manifest"), str_field("clip", "Default Clip"), bool_field("armed", "Armed")});
    add("nova.Ragdoll", "ragdoll", "Ragdoll", "Animation",
        {bool_field("on_death", "Ragdoll On Death"), f32_field("muscle", "Muscle Strength", 0, 1),
         f32_field("recover", "Recover After", 0, 60, "s")});
    add("nova.Audio", "audio", "Audio", "Audio & FX", {});
    add("nova.Vfx", "vfx", "VFX", "Audio & FX", {});
    add("nova.UiWidget", "ui", "UI Widget", "UI",
        {bool_field("prompt", "Interact Prompt"), bool_field("hp", "Health Bar"), bool_field("alert", "Alert Badge"),
         str_field("lbl", "World Label")});
    add("nova.Ai", "ai", "AI", "AI",
        {bool_field("guard", "Spawn Guard On Play"), bool_field("cover", "Cover Slot"), bool_field("vault", "Vaultable"),
         bool_field("sensor", "Sensor Cone"), f32_field("arc", "Scan Arc", 0, 360, "deg"),
         f32_field("rng", "Scan Range", 0, 200, "m"), f32_field("spd", "Scan Speed", 0, 10), str_field("pawn", "Pawn Asset")});
    add("nova.Script", "script", "Script", "Scripting",
        {str_field("path", "Script"), bool_field("on", "Enabled"), bool_field("ed", "Run In Editor")});
}

std::shared_ptr<const gameplay::actor::ActorAsset> make_wire_asset(const WireSpec& spec) {
    auto a = std::make_shared<gameplay::actor::ActorAsset>();
    a->name = "Wiring";
    if (spec.command == ActorCommand::None) return a;
    auto add = [&](u8 slot) {
        (void)a->graph.add_rule(ActorEvent::OnSignal, spec.command, spec.arg, 0.0f, spec.delay_sec, slot, false);
        a->graph.rules.back().filter_tag = std::string(kWireSignalTag);
    };
    if (spec.to_self) {
        add(0u);
    } else {
        if (spec.target_1 != 0) add(1u);
        if (spec.target_2 != 0 && spec.target_2 != spec.target_1) add(2u);
    }
    return a;
}

std::shared_ptr<const gameplay::actor::ActorAsset> make_play_asset(const gameplay::actor::ActorAsset& authored,
                                                                  const WireSpec* wire) {
    auto a = std::make_shared<gameplay::actor::ActorAsset>(authored);
    (void)a->graph.normalize_rule_ids();
    if (wire != nullptr) {
        const auto w = make_wire_asset(*wire);
        for (const auto& r : w->graph.rules) {
            (void)a->graph.add_rule(r.trigger, r.command, r.command_arg_str, r.command_arg_num, r.delay_sec,
                                    r.target_slot, r.one_shot);
            a->graph.rules.back().filter_tag = r.filter_tag;
        }
    }
    return a;
}

Event make_wire_trigger(PersistentId sender) {
    Event e{};
    e.key = actor_event_key(ActorEvent::OnSignal);
    e.source = sender;
    e.target = sender;
    e.tag = std::string(kWireSignalTag);
    return e;
}

ActorRuntime::ActorRuntime(EventBus& bus) : bus_(bus) {
    sub_ = bus_.subscribe(TypeKey{}, kCorePlugin, [this](const Event& e) { on_event(e); });
}

ActorRuntime::~ActorRuntime() {
    (void)bus_.unsubscribe(sub_);
}

bool ActorRuntime::spawn(PersistentId id, std::shared_ptr<const gameplay::actor::ActorAsset> asset,
                         PersistentId wire_1, PersistentId wire_2) {
    if (id == 0 || !asset) return false;
    instances_.insert_or_assign(id, Instance{std::move(asset), {}, wire_1, wire_2});
    return true;
}

bool ActorRuntime::despawn(PersistentId id) {
    std::erase_if(timers_, [id](const Timer& t) { return t.owner == id; });
    return instances_.erase(id) != 0;
}

void ActorRuntime::reset_all() noexcept {
    for (auto& [id, inst] : instances_) inst.runtime.reset();
    vars_.clear();
    timers_.clear();
}

void ActorRuntime::set_var(std::string_view name, f32 value) {
    if (name.empty()) return;
    auto it = vars_.find(name);
    if (it == vars_.end()) {
        it = vars_.emplace(std::string(name), 0.0f).first;
    } else if (it->second == value) {
        return; // unchanged: no OnVarChanged
    }
    it->second = value;
    (void)broadcast(ActorEvent::OnVarChanged, name, value);
    if (var_listener_) var_listener_(name, value);
}

bool ActorRuntime::has_timer(PersistentId owner, std::string_view name) const noexcept {
    for (const Timer& t : timers_) {
        if (t.owner == owner && t.name == name) return true;
    }
    return false;
}

std::vector<ActorRuntime::TimerSnapshot> ActorRuntime::timer_snapshots() const {
    std::vector<TimerSnapshot> out;
    out.reserve(timers_.size());
    for (const Timer& t : timers_) {
        out.push_back(TimerSnapshot{t.owner, t.name, t.period, t.left, t.repeat});
    }
    return out;
}

void ActorRuntime::set_breakpoint(PersistentId actor_id, u32 rule_id, bool enabled) {
    if (rule_id == 0u) return;
    auto it = std::find_if(breakpoints_.begin(), breakpoints_.end(),
                           [&](const auto& bp) { return bp.first == actor_id && bp.second == rule_id; });
    if (enabled) {
        if (it == breakpoints_.end()) breakpoints_.emplace_back(actor_id, rule_id);
    } else if (it != breakpoints_.end()) {
        breakpoints_.erase(it);
    }
}

bool ActorRuntime::has_breakpoint(PersistentId actor_id, u32 rule_id) const noexcept {
    for (const auto& bp : breakpoints_) {
        if (bp.second == rule_id && (bp.first == actor_id || bp.first == 0u)) return true;
    }
    return false;
}

bool ActorRuntime::run_logic_command(PersistentId target, const ActorCommandMessage& c) {
    switch (c.command) {
        case ActorCommand::SetVar:
            set_var(c.arg_str, c.arg_num);
            return true;
        case ActorCommand::AddVar:
            if (!c.arg_str.empty()) set_var(c.arg_str, var(c.arg_str) + c.arg_num);
            return true;
        case ActorCommand::StartTimer: {
            const f32 period = std::max(c.arg_num, 0.05f);
            for (Timer& t : timers_) {
                if (t.owner == target && t.name == c.arg_str) { // restart
                    t.period = period;
                    t.left = period;
                    t.repeat = c.repeat;
                    return true;
                }
            }
            timers_.push_back(Timer{target, c.arg_str, period, period, c.repeat});
            return true;
        }
        case ActorCommand::StopTimer:
            std::erase_if(timers_, [&](const Timer& t) {
                return t.owner == target && (c.arg_str.empty() || t.name == c.arg_str);
            });
            return true;
        default:
            return false;
    }
}

usize ActorRuntime::pending_delays(PersistentId id) const noexcept {
    const auto it = instances_.find(id);
    return it == instances_.end() ? 0u : it->second.runtime.pending_count();
}

usize ActorRuntime::broadcast(ActorEvent ev, std::string_view tag, f32 value, const math::Vec3& pos,
                              PersistentId source) {
    const TypeKey key = actor_event_key(ev);
    if (!key.valid()) return 0u;
    usize n = 0u;
    for (const auto& [id, inst] : instances_) {
        Event out{};
        out.key = key;
        out.source = source;
        out.target = id;
        out.tag = std::string(tag);
        out.value = value;
        out.pos = pos;
        if (bus_.publish(std::move(out))) ++n;
    }
    return n;
}

void ActorRuntime::tick(f32 dt) {
    for (auto& [id, inst] : instances_) {
        scratch_.clear();
        inst.runtime.step_delays(dt, scratch_);
        if (!scratch_.empty()) emit(id, scratch_);
    }
    if (dt <= 0.0f || timers_.empty()) return;
    // Timers: fired after the loop so an OnTimer rule that restarts / stops timers cannot touch this vector.
    std::vector<std::pair<PersistentId, std::string>> fired;
    for (Timer& t : timers_) {
        t.left -= dt;
        if (t.left > 0.0f) continue;
        fired.emplace_back(t.owner, t.name);
        if (t.repeat) {
            t.left += t.period;
            if (t.left <= 0.0f) t.left = t.period; // a huge dt fires once, not a burst
        }
    }
    std::erase_if(timers_, [](const Timer& t) { return !t.repeat && t.left <= 0.0f; });
    for (auto& [owner, name] : fired) {
        Event e{};
        e.key = actor_event_key(ActorEvent::OnTimer);
        e.source = owner;
        e.target = owner;
        e.tag = std::move(name);
        (void)bus_.publish(std::move(e));
    }
}

void ActorRuntime::on_event(const Event& e) {
    if (e.target == 0) return; // actor graphs react only to events addressed to them
    const ActorEvent ev = actor_event_from_key(e.key);
    if (ev == ActorEvent::None) return;
    const auto it = instances_.find(e.target);
    if (it == instances_.end()) return;

    ActorEventMessage msg{};
    msg.event = ev;
    msg.tag = e.tag;
    msg.value = e.value;
    msg.world_pos = e.pos;
    msg.world_dir = e.dir;
    scratch_.clear();
    Instance& inst = it->second;
    gameplay::actor::ActorStateSnapshot state{};
    if (state_query_ && !state_query_(e.target, state)) state = {};
    state.vars = &vars_;
    inst.runtime.on_event(inst.asset->graph, msg, inst.wire_1, inst.wire_2, scratch_, &state);
    if (trace_listener_ && !inst.runtime.last_fired_rules().empty()) {
        for (u32 rid : inst.runtime.last_fired_rules()) {
            const auto* r = inst.asset->graph.find_rule(rid);
            RuleTrace tr{};
            tr.actor_id = e.target;
            tr.rule_id = rid;
            tr.trigger = ev;
            tr.command = r ? r->command : ActorCommand::None;
            tr.tag = !e.tag.empty() ? e.tag : (r ? r->command_arg_str : std::string{});
            tr.value = e.value;
            tr.hit_breakpoint = has_breakpoint(e.target, rid);
            trace_listener_(tr);
        }
    }
    if (!scratch_.empty()) emit(e.target, scratch_);
}

void ActorRuntime::emit(PersistentId self, const std::vector<ActorCommandMessage>& cmds) {
    for (const auto& c : cmds) {
        const PersistentId target = c.target_guid != 0 ? c.target_guid : self;
        if (run_logic_command(target, c)) continue;
        Event out{};
        out.source = self;
        out.target = target;
        out.tag = c.arg_str;
        out.value = c.arg_num;
        if (c.command == ActorCommand::EmitSignal) {
            out.key = actor_event_key(ActorEvent::OnSignal);
        } else {
            out.key = actor_command_key(c.command);
            if (!out.key.valid()) continue;
        }
        (void)bus_.publish(std::move(out));
    }
}

} // namespace nova::world
