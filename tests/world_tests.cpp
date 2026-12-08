#include "nova/gameplay/actor/actor_io.hpp"
#include "nova/world/actor_runtime.hpp"
#include "nova/world/actor_behaviors.hpp"
#include "nova/world/component_registry.hpp"
#include "nova/world/event_bus.hpp"
#include "nova/world/game_flow.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace nova::world;
using nova::u64;
using nova::gameplay::actor::ActorAsset;
using nova::gameplay::actor::ActorCommand;
using nova::gameplay::actor::ActorEvent;
using nova::gameplay::actor::make_actor_template;

namespace {

Event ev(const char* key, PersistentId target = 0, std::string tag = {}) {
    Event e{};
    e.key = TypeKey(key);
    e.target = target;
    e.tag = std::move(tag);
    return e;
}

// Records every command/event the actor runtime publishes, as "key-name@target:tag".
struct Trace {
    std::vector<std::string> lines;
    SubscriptionId sub = 0;
    explicit Trace(EventBus& bus) {
        sub = bus.subscribe(TypeKey{}, kCorePlugin, [this](const Event& e) {
            std::string name = "?";
            if (const auto c = actor_command_from_key(e.key); c != ActorCommand::None) {
                name = std::string("cmd.") + nova::gameplay::actor::actor_command_name(c);
            } else if (const auto v = actor_event_from_key(e.key); v != ActorEvent::None) {
                name = std::string("event.") + nova::gameplay::actor::actor_event_name(v);
            }
            lines.push_back(name + "@" + std::to_string(e.target) + ":" + e.tag);
        });
    }
    [[nodiscard]] bool has(const std::string& s) const {
        for (const auto& l : lines) if (l == s) return true;
        return false;
    }
};

std::shared_ptr<const ActorAsset> asset_with_rules(void (*build)(ActorAsset&)) {
    auto a = std::make_shared<ActorAsset>(make_actor_template("custom"));
    a->graph.rules.clear();
    build(*a);
    return a;
}

} // namespace

// ---- EventBus --------------------------------------------------------------------------------------------

TEST_CASE("world.event_bus: publish is deferred and delivery is FIFO by key") {
    EventBus bus;
    std::vector<std::string> got;
    bus.subscribe(TypeKey("a"), kCorePlugin, [&](const Event& e) { got.push_back("a:" + e.tag); });
    bus.subscribe(TypeKey("b"), kCorePlugin, [&](const Event& e) { got.push_back("b:" + e.tag); });
    bus.publish(ev("a", 0, "1"));
    bus.publish(ev("b", 0, "2"));
    bus.publish(ev("a", 0, "3"));
    CHECK(got.empty()); // nothing runs inside publish()
    const auto r = bus.dispatch();
    CHECK(got == std::vector<std::string>{"a:1", "b:2", "a:3"});
    CHECK(r.waves == 1u);
    CHECK(r.delivered == 3u);
    CHECK(bus.pending() == 0u);
}

TEST_CASE("world.event_bus: handlers publishing go to the next wave, never recurse") {
    EventBus bus;
    std::vector<std::string> got;
    bus.subscribe(TypeKey("ping"), kCorePlugin, [&](const Event& e) {
        got.push_back("ping" + e.tag);
        if (e.tag.size() < 3) bus.publish(ev("ping", 0, e.tag + "+"));
    });
    bus.publish(ev("ping", 0, ""));
    const auto r = bus.dispatch();
    CHECK(got == std::vector<std::string>{"ping", "ping+", "ping++", "ping+++"});
    CHECK(r.waves == 4u);
}

TEST_CASE("world.event_bus: an endless ping-pong is capped per dispatch and stays queued") {
    EventBus bus;
    int calls = 0;
    bus.subscribe(TypeKey("loop"), kCorePlugin, [&](const Event&) {
        ++calls;
        bus.publish(ev("loop"));
    });
    bus.publish(ev("loop"));
    const auto r = bus.dispatch(8);
    CHECK(r.waves == 8u);
    CHECK(calls == 8);
    CHECK(r.deferred == 1u);
    CHECK(bus.pending() == 1u);
    (void)bus.dispatch(2);
    CHECK(calls == 10);
}

TEST_CASE("world.event_bus: subscribe/unsubscribe during dispatch is safe and well defined") {
    EventBus bus;
    std::vector<std::string> got;
    SubscriptionId late = 0;
    SubscriptionId victim = 0;
    bus.subscribe(TypeKey("x"), kCorePlugin, [&](const Event& e) {
        got.push_back("first:" + e.tag);
        if (e.tag == "1") {
            (void)bus.unsubscribe(victim); // victim must not see event 1 (it comes after us)
            late = bus.subscribe(TypeKey("x"), kCorePlugin, [&](const Event& e2) { got.push_back("late:" + e2.tag); });
            for (int i = 0; i < 64; ++i) {  // force growth: would reallocate subs_ if not deferred
                (void)bus.subscribe(TypeKey("unused"), kCorePlugin, [](const Event&) {});
            }
        }
    });
    victim = bus.subscribe(TypeKey("x"), kCorePlugin, [&](const Event& e) { got.push_back("victim:" + e.tag); });
    bus.publish(ev("x", 0, "1"));
    bus.publish(ev("x", 0, "2"));
    (void)bus.dispatch();
    CHECK(got == std::vector<std::string>{"first:1", "first:2", "late:2"});
    CHECK(late != 0u);
    CHECK(bus.subscriber_count() == 2u + 64u);
}

TEST_CASE("world.event_bus: unsubscribe_owner removes a plugin's handlers in one call") {
    EventBus bus;
    int core = 0, plugin = 0;
    bus.subscribe(TypeKey("e"), kCorePlugin, [&](const Event&) { ++core; });
    bus.subscribe(TypeKey("e"), 7u, [&](const Event&) { ++plugin; });
    bus.subscribe(TypeKey{}, 7u, [&](const Event&) { ++plugin; });
    CHECK(bus.unsubscribe_owner(7u) == 2u);
    bus.publish(ev("e"));
    (void)bus.dispatch();
    CHECK(core == 1);
    CHECK(plugin == 0);
}

TEST_CASE("world.event_bus: the queue is bounded") {
    EventBus bus;
    for (nova::usize i = 0; i < EventBus::kMaxQueued; ++i) REQUIRE(bus.publish(ev("e")));
    CHECK_FALSE(bus.publish(ev("e")));
    CHECK(bus.dropped() == 1u);
    bus.clear_pending();
    CHECK(bus.pending() == 0u);
}

// ---- ComponentRegistry ------------------------------------------------------------------------------------

TEST_CASE("world.registry: the 12 built-in actor components are registered with schemas") {
    ComponentRegistry reg;
    register_builtin_actor_components(reg);
    CHECK(reg.size() == 12u);
    const auto* health = reg.find("nova.Health");
    REQUIRE(health != nullptr);
    CHECK(health->file_tag == "health");
    REQUIRE(health->field("max_hp") != nullptr);
    CHECK(health->field("max_hp")->unit == "HP");
    CHECK(reg.find_by_file_tag("ai") == reg.find("nova.Ai"));

    const auto all = reg.list();
    for (nova::usize i = 1; i < all.size(); ++i) CHECK(all[i - 1]->name < all[i]->name);
}

TEST_CASE("world.registry: every component tag the actor writer emits is known to the registry") {
    ComponentRegistry reg;
    register_builtin_actor_components(reg);
    ActorAsset a = make_actor_template("enemy_guard");
    for (auto id : nova::gameplay::actor::builtin_actor_template_ids()) {
        const ActorAsset t = make_actor_template(id);
        if (t.physics) a.physics = t.physics;
        if (t.health) a.health = t.health;
        if (t.motion) a.motion = t.motion;
        if (t.interaction) a.interaction = t.interaction;
        if (t.vfx) a.vfx = t.vfx;
    }
    a.script = nova::gameplay::actor::ScriptComponent{"Scripts/x.lua", true, false};
    REQUIRE(a.component_count() == 12u);
    const std::string text = nova::gameplay::actor::serialize_actor_json(a);
    int tags = 0;
    for (nova::usize p = text.find("\"comp\":\""); p != std::string::npos; p = text.find("\"comp\":\"", p + 1)) {
        const nova::usize s = p + 8;
        const std::string tag = text.substr(s, text.find('"', s) - s);
        if (tag.ends_with("_slot") || tag == "visual_part") continue; // sub-records of Audio / VFX / Visual
        INFO(tag);
        CHECK(reg.find_by_file_tag(tag) != nullptr);
        ++tags;
    }
    CHECK(tags == 12);
}

TEST_CASE("world.registry: plugins register, collide safely and unregister cleanly") {
    ComponentRegistry reg;
    register_builtin_actor_components(reg);
    const u64 e0 = reg.epoch();

    ComponentTypeInfo noise{};
    noise.name = "stealth.NoiseEmitter";
    noise.owner = 7u;
    noise.fields = {FieldDesc{"radius", "Radius", FieldType::F32, 0, 100, "m"}};
    CHECK(reg.register_type(noise) == RegisterResult::Ok);
    CHECK(reg.find("stealth.NoiseEmitter")->file_tag == "stealth.NoiseEmitter");
    CHECK(reg.find("stealth.NoiseEmitter")->label == "NoiseEmitter");
    CHECK(reg.epoch() > e0);

    CHECK(reg.register_type(noise) == RegisterResult::DuplicateName);
    ComponentTypeInfo fake{};
    fake.name = "nova.Health2";
    fake.owner = 7u;
    CHECK(reg.register_type(fake) == RegisterResult::ReservedNamespace);
    ComponentTypeInfo tag_clash{};
    tag_clash.name = "other.Thing";
    tag_clash.file_tag = "health";
    tag_clash.owner = 8u;
    CHECK(reg.register_type(tag_clash) == RegisterResult::DuplicateFileTag);
    for (const char* bad : {"", "NoDot", ".x", "x.", "has space.X", "a.b-c"}) {
        ComponentTypeInfo b{};
        b.name = bad;
        b.owner = 7u;
        INFO(bad);
        CHECK(reg.register_type(b) == RegisterResult::InvalidName);
    }
    CHECK(reg.size() == 13u);

    const u64 e1 = reg.epoch();
    CHECK(reg.unregister_owner(7u) == 1u);
    CHECK(reg.find("stealth.NoiseEmitter") == nullptr);
    CHECK(reg.size() == 12u);
    CHECK(reg.epoch() > e1);
    CHECK(reg.unregister_owner(7u) == 0u);
}

// ---- ActorRuntime -----------------------------------------------------------------------------------------

TEST_CASE("world.actor_runtime: an interactive door answers OnInteract with its graph commands") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    auto door = std::make_shared<const ActorAsset>(make_actor_template("interactive_door"));
    REQUIRE(rt.spawn(100u, door));

    Event in{};
    in.key = actor_event_key(ActorEvent::OnInteract);
    in.target = 100u;
    bus.publish(in);
    (void)bus.dispatch();
    CHECK(trace.has("cmd.Toggle@100:"));
    CHECK_FALSE(door->graph.has_pending_delays()); // shared asset untouched

    // Events for other entities or without a target are ignored.
    trace.lines.clear();
    in.target = 999u;
    bus.publish(in);
    in.target = 0u;
    bus.publish(in);
    (void)bus.dispatch();
    CHECK(trace.lines.size() == 2u); // only the two input events themselves
}

TEST_CASE("world.actor_runtime: delayed rules fire from tick(), one-shots re-arm on reset_all") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    rt.spawn(1u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnHit, ActorCommand::Detonate, {}, 0.0f, 1.5f, 0u, true);
    }));
    Event hit{};
    hit.key = actor_event_key(ActorEvent::OnHit);
    hit.target = 1u;
    bus.publish(hit);
    (void)bus.dispatch();
    CHECK(rt.pending_delays(1u) == 1u);
    CHECK_FALSE(trace.has("cmd.Detonate@1:"));

    rt.tick(1.0f);
    (void)bus.dispatch();
    CHECK_FALSE(trace.has("cmd.Detonate@1:"));
    rt.tick(0.6f);
    (void)bus.dispatch();
    CHECK(trace.has("cmd.Detonate@1:"));

    bus.publish(hit); // one-shot already used this session
    (void)bus.dispatch();
    CHECK(rt.pending_delays(1u) == 0u);
    rt.reset_all();   // new Play session
    bus.publish(hit);
    (void)bus.dispatch();
    CHECK(rt.pending_delays(1u) == 1u);
}

TEST_CASE("world.actor_runtime: rule conditions read the actor state through the state query") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    rt.spawn(5u, asset_with_rules([](ActorAsset& a) {
        const nova::u32 id = a.graph.add_rule(ActorEvent::OnDamaged, ActorCommand::Detonate);
        a.graph.find_rule(id)->condition = nova::gameplay::actor::ActorCondition::HealthBelow;
        a.graph.find_rule(id)->condition_value = 30.0f;
    }));
    Event dmg{};
    dmg.key = actor_event_key(ActorEvent::OnDamaged);
    dmg.target = 5u;

    // No query: defaults (full health) -> condition fails.
    bus.publish(dmg);
    (void)bus.dispatch();
    CHECK_FALSE(trace.has("cmd.Detonate@5:"));

    nova::f32 health = 0.8f;
    rt.set_state_query([&](PersistentId id, nova::gameplay::actor::ActorStateSnapshot& s) {
        if (id != 5u) return false;
        s.health_frac = health;
        return true;
    });
    bus.publish(dmg);
    (void)bus.dispatch();
    CHECK_FALSE(trace.has("cmd.Detonate@5:"));
    health = 0.2f;
    bus.publish(dmg);
    (void)bus.dispatch();
    CHECK(trace.has("cmd.Detonate@5:"));
}

TEST_CASE("world.actor_runtime: EmitSignal chains actors through the bus via wires") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    // Keypad (10) -> signal "open" to wire 1 (20). Door (20) only opens on signal "open".
    rt.spawn(10u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnInteract, ActorCommand::EmitSignal, "open", 0.0f, 0.0f, 1u);
    }), 20u);
    rt.spawn(20u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnSignal, ActorCommand::Open);
        a.graph.rules.back().filter_tag = "open";
        (void)a.graph.add_rule(ActorEvent::OnSignal, ActorCommand::Lock);
        a.graph.rules.back().filter_tag = "lock";
    }));
    Event press{};
    press.key = actor_event_key(ActorEvent::OnInteract);
    press.target = 10u;
    bus.publish(press);
    const auto r = bus.dispatch();
    CHECK(trace.has("event.OnSignal@20:open"));
    CHECK(trace.has("cmd.Open@20:open") == false); // Open has no arg; tag comes from the rule, not the signal
    CHECK(trace.has("cmd.Open@20:"));
    CHECK_FALSE(trace.has("cmd.Lock@20:"));
    CHECK(r.waves == 3u); // press -> signal -> command
}

TEST_CASE("world.actor_runtime: despawning a wired target mid-chain is safe") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    rt.spawn(10u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnInteract, ActorCommand::EmitSignal, "go", 0.0f, 0.0f, 1u);
    }), 20u);
    rt.spawn(20u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnSignal, ActorCommand::Detonate);
    }));
    // A system reacting to the first wave destroys the target before the signal arrives.
    bus.subscribe(actor_event_key(ActorEvent::OnInteract), kCorePlugin, [&](const Event&) { (void)rt.despawn(20u); });
    Event press{};
    press.key = actor_event_key(ActorEvent::OnInteract);
    press.target = 10u;
    bus.publish(press);
    (void)bus.dispatch();
    CHECK(trace.has("event.OnSignal@20:go")); // signal still travels
    CHECK_FALSE(trace.has("cmd.Detonate@20:")); // but nobody executes it
    CHECK_FALSE(rt.has(20u));
}

TEST_CASE("world.actor_runtime: identical input produces an identical trace (determinism)") {
    auto run = [] {
        EventBus bus;
        ActorRuntime rt(bus);
        Trace trace(bus);
        for (nova::u32 i = 0; i < 9u; ++i) {
            const auto id = nova::gameplay::actor::builtin_actor_template_ids()[i];
            rt.spawn(1000u + i, std::make_shared<const ActorAsset>(make_actor_template(id)), 1000u + (i + 1u) % 9u);
        }
        for (int frame = 0; frame < 30; ++frame) {
            for (nova::u32 i = 0; i < 9u; ++i) {
                Event e{};
                e.key = actor_event_key(static_cast<ActorEvent>(1 + (frame + static_cast<int>(i)) % 19));
                e.target = 1000u + i;
                e.value = static_cast<float>(frame);
                bus.publish(e);
            }
            rt.tick(1.0f / 60.0f);
            (void)bus.dispatch();
        }
        return trace.lines;
    };
    const auto a = run();
    const auto b = run();
    CHECK(a.size() > 270u);
    CHECK(a == b);
}

TEST_CASE("world.actor_runtime: destroying the runtime unsubscribes it from the bus") {
    EventBus bus;
    const auto before = bus.subscriber_count();
    {
        ActorRuntime rt(bus);
        CHECK(bus.subscriber_count() == before + 1u);
    }
    CHECK(bus.subscriber_count() == before);
    Event e{};
    e.key = actor_event_key(ActorEvent::OnHit);
    e.target = 5u;
    bus.publish(e);
    (void)bus.dispatch(); // must not call into the destroyed runtime
}

// ---- Event Wiring on the bus (Studio Phase 2b) ------------------------------------------------------------

TEST_CASE("world.wiring: a wire fires its action on both targets once, after the delay") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    WireSpec w{};
    w.command = ActorCommand::UnlockAndOpen;
    w.delay_sec = 2.0f;
    w.target_1 = 20u;
    w.target_2 = 30u;
    REQUIRE(rt.spawn(10u, make_wire_asset(w), w.target_1, w.target_2));

    bus.publish(make_wire_trigger(10u));
    (void)bus.dispatch();
    CHECK_FALSE(trace.has("cmd.UnlockAndOpen@20:"));
    rt.tick(2.01f);
    (void)bus.dispatch();
    CHECK(trace.has("cmd.UnlockAndOpen@20:"));
    CHECK(trace.has("cmd.UnlockAndOpen@30:"));

    // Same guid in both slots executes once; to_self addresses the sender.
    EventBus bus2;
    ActorRuntime rt2(bus2);
    Trace t2(bus2);
    WireSpec dup{};
    dup.command = ActorCommand::Detonate;
    dup.target_1 = dup.target_2 = 7u;
    rt2.spawn(1u, make_wire_asset(dup), 7u, 7u);
    WireSpec self{};
    self.command = ActorCommand::AlertAI;
    self.to_self = true;
    rt2.spawn(2u, make_wire_asset(self));
    bus2.publish(make_wire_trigger(1u));
    bus2.publish(make_wire_trigger(2u));
    (void)bus2.dispatch();
    int detonations = 0;
    for (const auto& l : t2.lines) detonations += (l == "cmd.Detonate@7:") ? 1 : 0;
    CHECK(detonations == 1);
    CHECK(t2.has("cmd.AlertAI@2:"));
}

TEST_CASE("world.play_asset: authored graph and Inspector wiring run in one instance") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    const ActorAsset door = make_actor_template("interactive_door"); // OnInteract -> Toggle (self)
    WireSpec w{};
    w.command = ActorCommand::Detonate;
    w.target_1 = 20u;
    const auto play = make_play_asset(door, &w);
    CHECK(play->graph.rules.size() == door.graph.rules.size() + 1u);
    REQUIRE(rt.spawn(10u, play, w.target_1));

    bus.publish(ev("nova.event.OnInteract", 10u));
    (void)bus.dispatch();
    CHECK(trace.has("cmd.Toggle@10:"));
    CHECK_FALSE(trace.has("cmd.Detonate@20:"));

    bus.publish(make_wire_trigger(10u));
    (void)bus.dispatch();
    CHECK(trace.has("cmd.Detonate@20:"));

    // Rule ids stay unique after the merge (Actor Studio edits rules by id).
    for (nova::usize i = 0; i < play->graph.rules.size(); ++i)
        for (nova::usize j = i + 1; j < play->graph.rules.size(); ++j)
            CHECK(play->graph.rules[i].id != play->graph.rules[j].id);

    // No wire: the authored graph alone.
    CHECK(make_play_asset(door, nullptr)->graph.rules.size() == door.graph.rules.size());
}

TEST_CASE("world.templates: starter graphs hand their decision to the Inspector wiring") {
    // Keypad: [E] -> beep + fire the wiring; the wiring (here UnlockAndOpen on two doors) does the rest.
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    WireSpec w{};
    w.command = ActorCommand::UnlockAndOpen;
    w.target_1 = 20u;
    w.target_2 = 30u;
    REQUIRE(rt.spawn(10u, make_play_asset(make_actor_template("keypad_switch"), &w), w.target_1, w.target_2));
    bus.publish(ev("nova.event.OnInteract", 10u));
    for (int i = 0; i < 3 && bus.pending() > 0; ++i) (void)bus.dispatch();
    CHECK(trace.has("cmd.PlaySound@10:interact"));
    CHECK(trace.has("cmd.UnlockAndOpen@20:"));
    CHECK(trace.has("cmd.UnlockAndOpen@30:"));

    // Trigger zone wired to Detonate: entering fires it; no wiring -> nothing but the signal.
    WireSpec d{};
    d.command = ActorCommand::Detonate;
    d.target_1 = 40u;
    REQUIRE(rt.spawn(11u, make_play_asset(make_actor_template("trigger_zone"), &d), d.target_1));
    bus.publish(ev("nova.event.OnEnter", 11u));
    for (int i = 0; i < 3 && bus.pending() > 0; ++i) (void)bus.dispatch();
    CHECK(trace.has("cmd.Detonate@40:"));

    // Turret: spotted -> alarm + alert + wiring; [E] toggles (hack) itself.
    REQUIRE(rt.spawn(12u, make_play_asset(make_actor_template("security_turret"), nullptr)));
    bus.publish(ev("nova.event.OnSpotted", 12u));
    bus.publish(ev("nova.event.OnInteract", 12u));
    for (int i = 0; i < 3 && bus.pending() > 0; ++i) (void)bus.dispatch();
    CHECK(trace.has("cmd.AlertAI@12:"));
    CHECK(trace.has("cmd.PlaySound@12:alert"));
    CHECK(trace.has("event.OnSignal@12:nova.wire"));
    CHECK(trace.has("cmd.Toggle@12:"));

    // Guard: Play start spawns its pawn quietly.
    REQUIRE(rt.spawn(13u, make_play_asset(make_actor_template("enemy_guard"), nullptr)));
    bus.publish(ev("nova.event.OnSpawn", 13u));
    for (int i = 0; i < 3 && bus.pending() > 0; ++i) (void)bus.dispatch();
    CHECK(trace.has("cmd.SpawnAI@13:"));

    // Cover: hits and destruction are graph decisions.
    REQUIRE(rt.spawn(14u, make_play_asset(make_actor_template("tactical_cover"), nullptr)));
    bus.publish(ev("nova.event.OnDamaged", 14u));
    bus.publish(ev("nova.event.OnDeath", 14u));
    for (int i = 0; i < 3 && bus.pending() > 0; ++i) (void)bus.dispatch();
    CHECK(trace.has("cmd.PlayFX@14:hit"));
    CHECK(trace.has("cmd.PlayFX@14:debris"));

    // Barrel wired to a blast door: death detonates and fires the wiring.
    WireSpec bw{};
    bw.command = ActorCommand::UnlockAndOpen;
    bw.target_1 = 50u;
    REQUIRE(rt.spawn(15u, make_play_asset(make_actor_template("explosive_barrel"), &bw), bw.target_1));
    bus.publish(ev("nova.event.OnDeath", 15u));
    for (int i = 0; i < 3 && bus.pending() > 0; ++i) (void)bus.dispatch();
    CHECK(trace.has("cmd.Detonate@15:"));
    CHECK(trace.has("cmd.UnlockAndOpen@50:"));
}

TEST_CASE("world.templates: every starter role ships a decision graph") {
    for (const char* tid : {"explosive_barrel", "interactive_door", "tactical_cover", "security_turret", "keypad_switch",
                            "trigger_zone", "enemy_guard", "medkit_pickup", "elevator_platform"}) {
        INFO(tid);
        CHECK_FALSE(make_actor_template(tid).graph.rules.empty());
    }
    CHECK(nova::gameplay::actor::parse_actor_command("SpawnAI") == ActorCommand::SpawnAI);
}

TEST_CASE("world.wiring: chain reactions run as bounded waves, not recursion") {
    // 50 barrels each wired to the next; the bridge fires the next barrel's wire when it "detonates".
    EventBus bus;
    ActorRuntime rt(bus);
    for (PersistentId i = 1; i <= 50; ++i) {
        WireSpec w{};
        w.command = ActorCommand::Detonate;
        w.target_1 = i + 1;
        rt.spawn(i, make_wire_asset(w), w.target_1);
    }
    int detonated = 0;
    bus.subscribe(actor_command_key(ActorCommand::Detonate), kCorePlugin, [&](const Event& e) {
        ++detonated;
        bus.publish(make_wire_trigger(e.target)); // what detonate_smart_actor -> dispatch_smart_signal does
    });
    bus.publish(make_wire_trigger(1u));
    nova::u32 frames = 0;
    while (bus.pending() > 0 && frames < 100) {
        const auto r = bus.dispatch(8);
        CHECK(r.waves <= 8u);
        ++frames;
    }
    CHECK(detonated == 50);   // whole chain completes...
    CHECK(frames > 1u);       // ...spread over frames instead of one deep call stack
}

TEST_CASE("world.wiring: a sender without targets produces nothing") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    WireSpec none{};
    none.command = ActorCommand::Toggle;
    rt.spawn(5u, make_wire_asset(none));
    bus.publish(make_wire_trigger(5u));
    (void)bus.dispatch();
    CHECK(trace.lines.size() == 1u); // only the trigger itself
}

// ---- Phase 6: built-in actor behaviours (pure, engine-side) ----------------------------------------------

namespace bh = nova::world::behavior;

TEST_CASE("world.behavior: auto door opens near the player, closes away, never while locked") {
    bh::MotionParams p{};
    p.auto_trigger = true;
    p.open_amount = 90.0f;
    bh::MotionState s{};
    auto st = bh::step_door(p, s, 1.0f, 1.0f / 60.0f, {0, 0, 0}, 0.0f);
    CHECK(st.toggled);
    CHECK(s.is_open);
    for (int i = 0; i < 600; ++i) st = bh::step_door(p, s, 1.0f, 1.0f / 60.0f, {0, 0, 0}, st.yaw_deg);
    CHECK(st.yaw_deg == doctest::Approx(90.0f).epsilon(0.01));
    st = bh::step_door(p, s, 10.0f, 1.0f / 60.0f, {0, 0, 0}, st.yaw_deg);
    CHECK(st.toggled);
    CHECK_FALSE(s.is_open);

    bh::MotionState locked{};
    p.locked = true;
    CHECK_FALSE(bh::step_door(p, locked, 0.5f, 0.1f, {0, 0, 0}, 0.0f).toggled);
    CHECK_FALSE(bh::toggle_motion(p, locked));
}

TEST_CASE("world.behavior: sliding door moves along its local right axis") {
    bh::MotionParams p{};
    p.sliding = true;
    p.open_amount = 1.25f;
    bh::MotionState s{};
    s.rest_pos = {2.0f, 0.0f, 3.0f};
    REQUIRE(bh::toggle_motion(p, s));
    bh::DoorStep st{};
    for (int i = 0; i < 2000; ++i) st = bh::step_door(p, s, 50.0f, 1.0f / 60.0f, st.position, 0.0f);
    CHECK(st.position.x == doctest::Approx(3.25f).epsilon(0.01));
    CHECK(st.position.z == doctest::Approx(3.0f));
}

TEST_CASE("world.behavior: elevator toggles once per step-on, reaches the top and carries the rider") {
    bh::MotionParams p{};
    p.auto_trigger = true;
    p.open_amount = 4.0f;
    p.open_speed = 2.0f;
    bh::MotionState s{};
    float carried = 0.0f;
    auto r = bh::step_elevator(p, s, true, 0.1f);
    CHECK(r.toggled);
    carried += r.dy;
    for (int i = 0; i < 100; ++i) {
        r = bh::step_elevator(p, s, true, 0.1f);
        CHECK_FALSE(r.toggled); // still standing: no re-toggle
        carried += r.dy;
    }
    CHECK(r.y == doctest::Approx(4.0f));
    CHECK(carried == doctest::Approx(4.0f));
    CHECK(bh::standing_on_platform({0.5f, 4.2f, 0.0f}, {0, 0, 0}, 1.0f, 1.0f, 4.0f));
    CHECK_FALSE(bh::standing_on_platform({0.5f, 5.0f, 0.0f}, {0, 0, 0}, 1.0f, 1.0f, 4.0f));
}

TEST_CASE("world.behavior: medkit heals only injured players, then respawns after its timer") {
    bh::PickupState s{};
    float hp = 100.0f;
    CHECK(bh::pickup_try_collect(s, 25.0f, 1.5f, 0.5f, hp, 100.0f) == 0.0f); // full health: ignored
    hp = 40.0f;
    CHECK(bh::pickup_try_collect(s, 25.0f, 1.5f, 3.0f, hp, 100.0f) == 0.0f); // too far
    CHECK(bh::pickup_try_collect(s, 5.0f, 1.5f, 0.5f, hp, 100.0f) == doctest::Approx(10.0f)); // min heal
    CHECK(hp == doctest::Approx(50.0f));
    hp = 95.0f;
    bh::PickupState s2{};
    CHECK(bh::pickup_try_collect(s2, 50.0f, 1.5f, 0.5f, hp, 100.0f) > 0.0f);
    CHECK(hp == doctest::Approx(100.0f)); // clamped
    int frames = 0;
    while (!bh::pickup_wait_respawn(s2, 0.5f)) ++frames;
    CHECK(frames == 19); // 10 s at 0.5 s steps
    const auto pose = bh::pickup_hover(s, 0.0f, {0, 1, 0}, 30.0f);
    CHECK(pose.y == doctest::Approx(1.0f));
    CHECK(pose.yaw_deg == doctest::Approx(30.0f));
}

TEST_CASE("world.behavior: trigger zone fires on entry, once when one-shot") {
    bh::TriggerState s{};
    CHECK_FALSE(bh::step_trigger_zone(s, 3.0f, true, 10.0f));
    CHECK(bh::step_trigger_zone(s, 3.0f, true, 2.0f));
    CHECK_FALSE(bh::step_trigger_zone(s, 3.0f, true, 2.0f)); // still inside
    CHECK_FALSE(bh::step_trigger_zone(s, 3.0f, true, 10.0f));
    CHECK_FALSE(bh::step_trigger_zone(s, 3.0f, true, 2.0f)); // one-shot used
    bh::TriggerState r{};
    CHECK(bh::step_trigger_zone(r, 3.0f, false, 2.0f));
    CHECK_FALSE(bh::step_trigger_zone(r, 3.0f, false, 10.0f));
    CHECK(bh::step_trigger_zone(r, 3.0f, false, 2.0f)); // repeatable
}

TEST_CASE("world.behavior: turret sees inside its cone and range, alarms with a cooldown") {
    bh::TurretState s{};
    const nova::math::Vec3 fwd{0, 0, -1};
    auto d = bh::turret_detect(s, 0.1f, {0, 0, 0}, fwd, {0, 0, -8}, 15.0f);
    CHECK(d.spotted);
    CHECK(d.alarm);
    d = bh::turret_detect(s, 0.1f, {0, 0, 0}, fwd, {0, 0, -8}, 15.0f);
    CHECK(d.spotted);
    CHECK_FALSE(d.alarm); // cooldown
    CHECK_FALSE(bh::turret_detect(s, 0.1f, {0, 0, 0}, fwd, {8, 0, -1}, 15.0f).spotted); // outside the cone
    CHECK_FALSE(bh::turret_detect(s, 0.1f, {0, 0, 0}, fwd, {0, 0, -20}, 15.0f).spotted); // out of range
    bh::turret_disable(s);
    CHECK_FALSE(s.alert_active);
    bh::TurretState sw{};
    CHECK(bh::turret_sweep_yaw(sw, 0.0f, 1.2f, 60.0f, 90.0f) == doctest::Approx(90.0f));
}

TEST_CASE("world.behavior: vault needs Space, proximity and moving toward the cover") {
    nova::math::Vec3 v{0, 0, 0};
    CHECK_FALSE(bh::try_vault(false, 1.0f, {0, 0, -1}, {0, 0, -1}, v));
    CHECK_FALSE(bh::try_vault(true, 1.0f, {0, 0, -1}, {0, 0, 1}, v)); // facing away
    CHECK(bh::try_vault(true, 1.0f, {0, 0, -1}, {0, 0, -1}, v));
    CHECK(v.y == doctest::Approx(6.2f));
    CHECK(v.z == doctest::Approx(-2.2f));
}

TEST_CASE("world.actor_runtime: player signals reach every actor; Target Player addresses the pawn") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    // Actor 7 opens when the player jumps; actor 8 hurts the player back when the player shoots it.
    rt.spawn(7u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnSignal, ActorCommand::Open);
        a.graph.rules.back().filter_tag = "player.jump";
    }));
    rt.spawn(8u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnSignal, ActorCommand::Damage, "", 10.0f, 0.0f,
                               nova::gameplay::actor::kTargetSlotPlayer);
        a.graph.rules.back().filter_tag = "player.fire";
        (void)a.graph.add_rule(ActorEvent::OnSignal, ActorCommand::EmitSignal, "reward", 0.0f, 0.0f,
                               nova::gameplay::actor::kTargetSlotPlayer);
        a.graph.rules.back().filter_tag = "player.fire";
    }));
    const std::string player = std::to_string(nova::gameplay::actor::kPlayerActorGuid);

    CHECK(rt.broadcast(ActorEvent::OnSignal, nova::gameplay::actor::kPlayerSignalJump) == 2u);
    (void)bus.dispatch();
    CHECK(trace.has("cmd.Open@7:"));
    CHECK_FALSE(trace.has("cmd.Damage@" + player + ":"));

    CHECK(rt.broadcast(ActorEvent::OnSignal, nova::gameplay::actor::kPlayerSignalFire, 0.0f, {},
                       nova::gameplay::actor::kPlayerActorGuid) == 2u);
    (void)bus.dispatch();
    CHECK(trace.has("cmd.Damage@" + player + ":"));
    // Emit Signal to the player becomes OnSignal addressed to the player (the host fires the pawn Blueprint).
    CHECK(trace.has("event.OnSignal@" + player + ":reward"));
    CHECK_FALSE(trace.has("cmd.Open@8:"));
}

TEST_CASE("world.actor_runtime: level variables, Var conditions, OnVarChanged and timers") {
    EventBus bus;
    ActorRuntime rt(bus);
    Trace trace(bus);
    using nova::gameplay::actor::ActorCondition;
    // Key pickups (1, 2, 3) add to "keys"; the vault door (9) opens once keys >= 3.
    for (PersistentId k : {1u, 2u, 3u}) {
        rt.spawn(k, asset_with_rules([](ActorAsset& a) {
            (void)a.graph.add_rule(ActorEvent::OnPickup, ActorCommand::AddVar, "keys", 1.0f);
        }));
    }
    rt.spawn(9u, asset_with_rules([](ActorAsset& a) {
        const nova::u32 id = a.graph.add_rule(ActorEvent::OnVarChanged, ActorCommand::Open);
        a.graph.find_rule(id)->filter_tag = "keys";
        a.graph.find_rule(id)->condition = ActorCondition::VarAbove;
        a.graph.find_rule(id)->condition_var = "keys";
        a.graph.find_rule(id)->condition_value = 2.5f;
    }));
    const auto pickup = [&](PersistentId id) {
        Event e{};
        e.key = actor_event_key(ActorEvent::OnPickup);
        e.target = id;
        bus.publish(e);
        (void)bus.dispatch();
    };
    pickup(1u);
    pickup(2u);
    CHECK(rt.var("keys") == doctest::Approx(2.0f));
    CHECK(trace.has("event.OnVarChanged@9:keys"));
    CHECK_FALSE(trace.has("cmd.Open@9:"));
    pickup(3u);
    CHECK(rt.var("keys") == doctest::Approx(3.0f));
    CHECK(trace.has("cmd.Open@9:"));
    CHECK(rt.var("never_set") == 0.0f);

    // Timers: one-shot after 1 s, repeating every 0.5 s until stopped.
    rt.spawn(20u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnSpawn, ActorCommand::StartTimer, "fuse", 1.0f);
        const nova::u32 rid = a.graph.add_rule(ActorEvent::OnSpawn, ActorCommand::StartTimer, "beep", 0.5f);
        a.graph.find_rule(rid)->timer_repeat = true;
        const nova::u32 tid = a.graph.add_rule(ActorEvent::OnTimer, ActorCommand::AddVar, "beeps", 1.0f);
        a.graph.find_rule(tid)->filter_tag = "beep";
        const nova::u32 fid = a.graph.add_rule(ActorEvent::OnTimer, ActorCommand::Detonate);
        a.graph.find_rule(fid)->filter_tag = "fuse";
        const nova::u32 sid = a.graph.add_rule(ActorEvent::OnTimer, ActorCommand::StopTimer, "beep");
        a.graph.find_rule(sid)->filter_tag = "fuse";
    }));
    Event sp{};
    sp.key = actor_event_key(ActorEvent::OnSpawn);
    sp.target = 20u;
    bus.publish(sp);
    (void)bus.dispatch();
    CHECK(rt.timer_count() == 2u);
    CHECK(rt.has_timer(20u, "fuse"));
    for (int i = 0; i < 6; ++i) { rt.tick(0.25f); (void)bus.dispatch(); } // 1.5 s
    CHECK(trace.has("cmd.Detonate@20:"));
    CHECK(rt.var("beeps") == doctest::Approx(2.0f)); // at 0.5 s and 1.0 s, then the fuse stopped it
    CHECK(rt.timer_count() == 0u);
    for (int i = 0; i < 4; ++i) { rt.tick(0.25f); (void)bus.dispatch(); }
    CHECK(rt.var("beeps") == doctest::Approx(2.0f));

    rt.reset_all();
    CHECK(rt.var("keys") == 0.0f);
}

TEST_CASE("world.actor_runtime: despawn drops the actor's timers") {
    EventBus bus;
    ActorRuntime rt(bus);
    rt.spawn(4u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnSpawn, ActorCommand::StartTimer, "t", 1.0f);
    }));
    Event sp{};
    sp.key = actor_event_key(ActorEvent::OnSpawn);
    sp.target = 4u;
    bus.publish(sp);
    (void)bus.dispatch();
    CHECK(rt.timer_count() == 1u);
    CHECK(rt.despawn(4u));
    CHECK(rt.timer_count() == 0u);
}

TEST_CASE("world.actor_runtime: the var listener sees every change once (SetVar, AddVar, set_var)") {
    EventBus bus;
    ActorRuntime rt(bus);
    std::vector<std::pair<std::string, nova::f32>> seen;
    rt.set_var_listener([&](std::string_view n, nova::f32 v) { seen.emplace_back(std::string(n), v); });
    rt.spawn(5u, asset_with_rules([](ActorAsset& a) {
        (void)a.graph.add_rule(ActorEvent::OnSpawn, ActorCommand::SetVar, "coins", 2.0f);
        (void)a.graph.add_rule(ActorEvent::OnSpawn, ActorCommand::AddVar, "coins", 3.0f);
    }));
    Event sp{};
    sp.key = actor_event_key(ActorEvent::OnSpawn);
    sp.target = 5u;
    bus.publish(sp);
    (void)bus.dispatch(8);
    rt.set_var("coins", 5.0f); // unchanged: no call
    rt.set_var("lives", 3.0f);
    REQUIRE(seen.size() == 3u);
    CHECK(seen[0].first == "coins");
    CHECK(seen[0].second == doctest::Approx(2.0f));
    CHECK(seen[1].second == doctest::Approx(5.0f));
    CHECK(seen[2].first == "lives");
}

// ---- Phase H.1: game flow ---------------------------------------------------------------------------

TEST_CASE("GameFlow: pause, win and lose freeze the game; the first ending decides") {
    GameFlow g;
    g.start("Scenes/Level1.nscene");
    CHECK(g.playing());
    CHECK_FALSE(g.frozen());
    g.tick(1.5f);
    CHECK(g.play_time() == doctest::Approx(1.5));
    CHECK(g.pause());
    CHECK_FALSE(g.pause());
    CHECK(g.frozen());
    g.tick(10.0f); // the clock stops while paused
    CHECK(g.play_time() == doctest::Approx(1.5));
    CHECK(g.toggle_pause());
    CHECK(g.playing());
    CHECK(g.win("Bridge secured"));
    CHECK(g.state() == GameState::Won);
    CHECK_FALSE(g.lose("too late"));
    CHECK(g.message() == "Bridge secured");
    CHECK_FALSE(g.pause());
    CHECK_FALSE(g.resume());
    g.tick(5.0f);
    CHECK(g.play_time() == doctest::Approx(1.5));
    g.retry();
    CHECK(g.playing());
    CHECK(g.message().empty());
    CHECK(g.lose(""));
    CHECK(g.message() == "Mission failed");
    CHECK(std::string(game_state_name(g.state())) == "Lost");
}

TEST_CASE("GameFlow: lives run out into Game Over, Retry refills them") {
    GameFlow g;
    g.rules.lives = 2;
    g.start("L1");
    CHECK(g.lives_limited());
    CHECK(g.lives_left() == 2);
    CHECK(g.player_died() == DeathOutcome::Respawn);
    CHECK(g.lives_left() == 1);
    CHECK(g.player_died() == DeathOutcome::GameOver);
    CHECK(g.state() == GameState::Lost);
    CHECK(g.message() == "Out of lives");
    CHECK(g.deaths() == 2u);
    g.retry();
    CHECK(g.playing());
    CHECK(g.lives_left() == 2);

    GameFlow u; // lives = 0: unlimited
    u.start("L1");
    for (int i = 0; i < 5; ++i) CHECK(u.player_died() == DeathOutcome::Respawn);
    CHECK(u.playing());
    CHECK(u.deaths() == 5u);
}

TEST_CASE("GameFlow: checkpoints belong to a level; lives and clock carry over") {
    GameFlow g;
    g.rules.lives = 3;
    g.start("L1");
    g.set_checkpoint("Gate", {4.0f, 0.5f, -2.0f}, 1.25f);
    REQUIRE(g.checkpoint().valid);
    CHECK(g.checkpoint().name == "Gate");
    CHECK(g.checkpoint().pos.x == doctest::Approx(4.0f));
    (void)g.player_died();
    g.tick(30.0f);
    g.enter_level("L2");
    CHECK(g.level() == "L2");
    CHECK_FALSE(g.checkpoint().valid);
    CHECK(g.lives_left() == 2);
    CHECK(g.play_time() == doctest::Approx(30.0));
    g.start("L1"); // a new play-through resets everything
    CHECK(g.lives_left() == 3);
    CHECK(g.deaths() == 0u);
    CHECK(g.play_time() == doctest::Approx(0.0));
}

TEST_CASE("GameSave: JSON round trip keeps level, player, checkpoint, vars and removed actors") {
    GameFlow g;
    g.rules.lives = 4;
    g.start("Scenes/Level2.nscene");
    g.set_checkpoint("Bunker", {1.0f, 2.0f, 3.0f}, -0.5f);
    (void)g.player_died();
    g.tick(125.0f);
    GameSave s;
    g.fill_save(s);
    s.player_pos = {10.5f, 0.0f, -7.25f};
    s.player_yaw = 2.0f;
    s.player_health = 42.0f;
    s.vars["keys"] = 2.0f;
    s.vars["alarm"] = 1.0f;
    s.destroyed = {7u, 0xFFFFFFFFFFFFFFF1ull};
    const std::string text = game_save_to_json(s);
    GameSave r;
    std::string err = "x";
    REQUIRE(game_save_from_json(text, r, &err));
    CHECK(err.empty());
    CHECK(r.level == "Scenes/Level2.nscene");
    CHECK(r.checkpoint.valid);
    CHECK(r.checkpoint.name == "Bunker");
    CHECK(r.checkpoint.pos.z == doctest::Approx(3.0f));
    CHECK(r.checkpoint.yaw == doctest::Approx(-0.5f));
    CHECK(r.player_pos.x == doctest::Approx(10.5f));
    CHECK(r.player_pos.z == doctest::Approx(-7.25f));
    CHECK(r.player_yaw == doctest::Approx(2.0f));
    CHECK(r.player_health == doctest::Approx(42.0f));
    CHECK(r.lives_left == 3);
    CHECK(r.play_time == doctest::Approx(125.0));
    REQUIRE(r.vars.size() == 2u);
    CHECK(r.vars["keys"] == doctest::Approx(2.0f));
    REQUIRE(r.destroyed.size() == 2u);
    CHECK(r.destroyed[1] == 0xFFFFFFFFFFFFFFF1ull);

    GameFlow h;
    h.rules.lives = 4;
    h.start("Other");
    h.restore(r);
    CHECK(h.playing());
    CHECK(h.level() == "Scenes/Level2.nscene");
    CHECK(h.lives_left() == 3);
    CHECK(h.checkpoint().name == "Bunker");
    CHECK(h.play_time() == doctest::Approx(125.0));
}

TEST_CASE("GameSave: other files are refused, missing keys keep defaults") {
    GameSave s;
    std::string err;
    CHECK_FALSE(game_save_from_json("not json", s, &err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(game_save_from_json(R"({"format":"SOMETHING_ELSE"})", s, &err));
    CHECK_FALSE(game_save_from_json("[1,2,3]", s, &err));
    REQUIRE(game_save_from_json(R"({"format":"NOVA_GAME_SAVE","level":"A","destroyed":[-4, 9],"vars":{"door":true}})", s, &err));
    CHECK(s.level == "A");
    CHECK_FALSE(s.checkpoint.valid);
    CHECK(s.player_health == doctest::Approx(100.0f));
    REQUIRE(s.destroyed.size() == 1u);
    CHECK(s.destroyed[0] == 9u);
    CHECK(s.vars["door"] == doctest::Approx(1.0f));
}

TEST_CASE("Save slots and play time text") {
    CHECK(sanitize_save_slot("") == "auto");
    CHECK(sanitize_save_slot("Slot 2") == "Slot_2");
    CHECK(sanitize_save_slot("../../etc/passwd") == "etcpasswd");
    CHECK(sanitize_save_slot("a?b*c") == "abc");
    CHECK(sanitize_save_slot(std::string(80, 'x')).size() == 40u);
    CHECK(format_play_time(0.0) == "0:00");
    CHECK(format_play_time(65.9) == "1:05");
    CHECK(format_play_time(3725.0) == "1:02:05");
    CHECK(format_play_time(-3.0) == "0:00");
}

TEST_CASE("Save list: newest first, other files skipped, saved_at round trip") {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "nova_save_list_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    auto write = [&](const std::string& file, const std::string& text) {
        std::ofstream f(dir / file, std::ios::binary);
        f << text;
    };
    GameSave a;
    a.level = "L1";
    a.saved_unix = 1000;
    a.play_time = 12.0;
    GameSave b;
    b.level = "L2";
    b.saved_unix = 5000;
    b.lives_left = 2;
    b.checkpoint.valid = true;
    write("slot1.nova.game.json", game_save_to_json(a));
    write("auto.nova.game.json", game_save_to_json(b));
    write("broken.nova.game.json", "{ nope");
    write("notes.txt", "hello");
    write("old.nova.save.json", game_save_to_json(a)); // the Lua save format is not listed
    const auto list = list_game_saves(dir);
    REQUIRE(list.size() == 2u);
    CHECK(list[0].slot == "auto");
    CHECK(list[0].level == "L2");
    CHECK(list[0].saved_unix == 5000);
    CHECK(list[0].lives_left == 2);
    CHECK(list[0].has_checkpoint);
    CHECK(list[1].slot == "slot1");
    CHECK(list[1].play_time == doctest::Approx(12.0));
    CHECK(list_game_saves(dir / "missing").empty());
    std::filesystem::remove_all(dir, ec);
}
