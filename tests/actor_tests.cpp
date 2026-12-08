#include <doctest/doctest.h>

#include "nova/gameplay/actor/actor_asset.hpp"
#include "nova/gameplay/actor/actor_io.hpp"
#include "nova/gameplay/actor/actor_overrides.hpp"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <vector>

using nova::u32;
using nova::usize;
using namespace nova::gameplay::actor;

TEST_CASE("NOVA Actor: starter templates compose exact components & dynamic Studio tabs") {
    const auto barrel = make_actor_template("explosive_barrel");
    CHECK(barrel.name == "Explosive_Barrel");
    CHECK(barrel.visual.has_value());
    CHECK(barrel.physics.has_value());
    CHECK(barrel.health.has_value());
    CHECK(barrel.health->explosive);
    CHECK(barrel.audio.has_value());
    CHECK(barrel.vfx.has_value());
    CHECK_FALSE(barrel.has_animator_tab());
    CHECK_FALSE(barrel.has_ai_tab());
    CHECK(barrel.has_physics_tab());
    CHECK(barrel.has_audio_fx_tab());

    const auto guard = make_actor_template("enemy_guard");
    CHECK(guard.has_animator_tab());
    CHECK(guard.has_physics_tab()); // Ragdoll tab
    CHECK(guard.ragdoll.has_value());
    CHECK(guard.has_ai_tab());
    CHECK(guard.has_audio_fx_tab());
    CHECK(guard.has_ui_tab());

    // Every built-in template id builds cleanly
    for (auto id : builtin_actor_template_ids()) {
        const auto a = make_actor_template(id);
        CHECK(a.component_count() >= 2u);
        CHECK_FALSE(a.name.empty());
    }
}

TEST_CASE("NOVA Actor: Event Graph immediate, delayed, tag-filtered & one-shot rules") {
    ActorGraph g;
    g.add_rule(ActorEvent::OnInteract, ActorCommand::PlaySound, "beep", 1.0f, 0.0f, 0u, false);
    g.add_rule(ActorEvent::OnInteract, ActorCommand::UnlockAndOpen, {}, 0.0f, 1.5f, 1u, true);

    std::vector<ActorCommandMessage> cmds;
    ActorEventMessage ev{};
    ev.event = ActorEvent::OnInteract;
    g.on_event(ev, 0xABCDu, 0x1234u, cmds);

    REQUIRE(cmds.size() == 1u);
    CHECK(cmds[0].command == ActorCommand::PlaySound);
    CHECK(cmds[0].arg_str == "beep");
    CHECK(cmds[0].target_guid == 0u);
    CHECK(g.has_pending_delays());
    CHECK(g.next_delay_remaining() == doctest::Approx(1.5f));

    // Step 1.0s -> not ready yet
    cmds.clear();
    g.step_delays(1.0f, cmds);
    CHECK(cmds.empty());
    CHECK(g.next_delay_remaining() == doctest::Approx(0.5f));

    // Step 0.6s -> delayed external UnlockAndOpen fires to wire #1
    g.step_delays(0.6f, cmds);
    REQUIRE(cmds.size() == 1u);
    CHECK(cmds[0].command == ActorCommand::UnlockAndOpen);
    CHECK(cmds[0].target_guid == 0xABCDu);
    CHECK_FALSE(g.has_pending_delays());

    // Firing again: one-shot rule must NOT queue a second delay, non-one-shot beep still fires
    cmds.clear();
    g.on_event(ev, 0xABCDu, 0x1234u, cmds);
    CHECK(cmds.size() == 1u);
    CHECK_FALSE(g.has_pending_delays());

    // Reset runtime -> one-shot fires again
    g.reset_runtime();
    cmds.clear();
    g.on_event(ev, 0xABCDu, 0x1234u, cmds);
    CHECK(g.has_pending_delays());
}

TEST_CASE("NOVA Actor: Instance Overrides apply cleanly without mutating defaults") {
    ActorAsset base = make_actor_template("interactive_door");
    REQUIRE(base.interaction.has_value());
    REQUIRE(base.motion.has_value());
    CHECK_FALSE(base.interaction->locked);

    ActorInstanceOverrides ov{};
    ov.actor_path = "Actors/Interactive_Door.nova.actor.json";
    ov.bool_overrides["locked"] = true;
    ov.float_overrides["open_amount"] = 120.0f;
    ov.string_overrides["prompt"] = "Unlock Vault";

    ActorAsset inst = base;
    ov.apply_to(inst);
    CHECK(inst.interaction->locked);
    CHECK(inst.motion->open_amount == doctest::Approx(120.0f));
    CHECK(inst.interaction->prompt == "Unlock Vault");
    CHECK_FALSE(base.interaction->locked); // base untouched
}

TEST_CASE("NOVA Actor: .nova.actor.json lossless round-trip and legacy .nova.prefab.json migration") {
    for (auto id : builtin_actor_template_ids()) {
        const ActorAsset orig = make_actor_template(id);
        const std::string json = serialize_actor_json(orig);
        ActorAsset loaded{};
        REQUIRE(deserialize_actor_json(json, loaded));
        CHECK(loaded.name == orig.name);
        CHECK(loaded.category == orig.category);
        CHECK(loaded.component_count() == orig.component_count());
        CHECK(loaded.variables.size() == orig.variables.size());
        CHECK(loaded.graph.rules.size() == orig.graph.rules.size());
        CHECK(loaded.has_animator_tab() == orig.has_animator_tab());
        CHECK(loaded.has_physics_tab() == orig.has_physics_tab());
        CHECK(loaded.has_audio_fx_tab() == orig.has_audio_fx_tab());
        CHECK(loaded.has_ui_tab() == orig.has_ui_tab());
        CHECK(loaded.has_ai_tab() == orig.has_ai_tab());
    }

    // Legacy v1 .nova.prefab.json migration
    const char* legacy = R"({
  "format": "NOVA_SMART_ACTOR",
  "version": 1,
  "name": "OldBarrel",
  "parts": [
    {"name":"OldBarrel","kind":0,"mesh_tag":"smart_barrel","pos":[0,0,0],"rot":[0,0,0],"scale":[1,1,1],"max_hp":60.0,"destr":true,"expl":true,"blast_r":9.5,"blast_tnt":6.0,"inter":false,"cover":false,"vault":false}
  ]
})";
    ActorAsset migrated{};
    REQUIRE(deserialize_actor_json(legacy, migrated));
    CHECK(migrated.name == "OldBarrel");
    REQUIRE(migrated.visual.has_value());
    REQUIRE(migrated.health.has_value());
    CHECK(migrated.health->explosive);
    CHECK(migrated.health->max_health == doctest::Approx(60.0f));
    CHECK(migrated.health->blast_radius == doctest::Approx(9.5f));
}

// ---- Phase 0 regression guards -------------------------------------------------------------

TEST_CASE("NOVA Actor: copying an asset never copies graph runtime state") {
    ActorAsset a = make_actor_template("interactive_door");
    a.graph.rules.clear();
    (void)a.graph.add_rule(ActorEvent::OnInteract, ActorCommand::Open, {}, 0.0f, 2.0f, 0u, true);

    std::vector<ActorCommandMessage> cmds;
    ActorEventMessage ev{};
    ev.event = ActorEvent::OnInteract;
    a.graph.on_event(ev, 0u, 0u, cmds); // legacy API: queues a delay + consumes the one-shot
    REQUIRE(a.graph.has_pending_delays());

    const ActorAsset copy = a;
    CHECK_FALSE(copy.graph.has_pending_delays());
    CHECK(copy.graph.rules.size() == a.graph.rules.size());

    ActorAsset assigned{};
    assigned = a;
    CHECK_FALSE(assigned.graph.has_pending_delays());
}

TEST_CASE("NOVA Actor: ActorGraphRuntime executes a const graph without touching it") {
    ActorGraph g;
    (void)g.add_rule(ActorEvent::OnDamaged, ActorCommand::PlaySound, "hit");
    (void)g.add_rule(ActorEvent::OnDamaged, ActorCommand::Detonate, {}, 0.0f, 0.5f, 2u, true);
    const ActorGraph& cg = g;

    ActorGraphRuntime rt;
    std::vector<ActorCommandMessage> out;
    ActorEventMessage ev{};
    ev.event = ActorEvent::OnDamaged;
    rt.on_event(cg, ev, 11u, 22u, out);
    REQUIRE(out.size() == 1u);
    CHECK(out[0].command == ActorCommand::PlaySound);
    CHECK(rt.pending_count() == 1u);
    CHECK_FALSE(g.has_pending_delays()); // the asset's own (legacy) runtime is untouched

    out.clear();
    rt.step_delays(0.6f, out);
    REQUIRE(out.size() == 1u);
    CHECK(out[0].command == ActorCommand::Detonate);
    CHECK(out[0].target_guid == 22u);

    // One-shot is per runtime: a second runtime (new Play session) fires it again.
    out.clear();
    rt.on_event(cg, ev, 11u, 22u, out);
    CHECK(rt.pending_count() == 0u);
    ActorGraphRuntime fresh;
    fresh.on_event(cg, ev, 11u, 22u, out);
    CHECK(fresh.pending_count() == 1u);
}

TEST_CASE("NOVA Actor: rule ids stay unique after load and further edits") {
    ActorAsset a = make_actor_template("explosive_barrel");
    REQUIRE(a.graph.rules.size() >= 3u);
    a.graph.rules[0].id = 7u;
    a.graph.rules[1].id = 7u; // duplicate, as written by older builds
    a.graph.rules[2].id = 0u; // invalid

    ActorAsset loaded{};
    REQUIRE(deserialize_actor_json(serialize_actor_json(a), loaded));
    const u32 added = loaded.graph.add_rule(ActorEvent::OnHit, ActorCommand::PlayFX, "spark");

    std::vector<u32> ids;
    for (const auto& r : loaded.graph.rules) ids.push_back(r.id);
    CHECK(std::find(ids.begin(), ids.end(), 0u) == ids.end());
    std::sort(ids.begin(), ids.end());
    CHECK(std::adjacent_find(ids.begin(), ids.end()) == ids.end());
    CHECK(added == ids.back());
    CHECK(loaded.graph.rules[0].id == 7u); // first occurrence keeps its id
}

TEST_CASE("NOVA Actor: save_actor_file replaces atomically and leaves no temp file") {
    const auto dir = std::filesystem::temp_directory_path() / "nova_actor_phase0";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto path = dir / "Prefabs" / "Door.nova.actor.json";

    ActorAsset a = make_actor_template("interactive_door");
    REQUIRE(save_actor_file(path, a)); // creates parent folders
    a.name = "Door_v2";
    REQUIRE(save_actor_file(path, a)); // replaces existing file

    ActorAsset loaded{};
    REQUIRE(load_actor_file(path, loaded));
    CHECK(loaded.name == "Door_v2");
    auto tmp = path;
    tmp += ".tmp";
    CHECK_FALSE(std::filesystem::exists(tmp));
    std::filesystem::remove_all(dir, ec);
}

// ---- Phase 1: structured JSON reader ------------------------------------------------------------

namespace {

// Every one of the 12 components populated with non-default values, plus variables and rules.
ActorAsset make_full_actor() {
    ActorAsset a = make_actor_template("enemy_guard");
    a.physics = PhysicsComponent{true, 2, 1, 3, 42.5f};
    a.health = HealthComponent{180.0f, true, true, 9.5f, 6.25f};
    a.motion = MotionComponent{MotionMode::Lift, 3.5f, 1.25f, true};
    a.interaction = InteractionComponent{true, "Open \"Vault\" \\ now", 3.5f, true, true, true, 25.0f, 12.0f};
    a.vfx = VfxComponent{{VfxSlot{"blast", "tnt_plume", 1.5f}, VfxSlot{"hit", "spark_shower", 0.75f}}};
    a.script = ScriptComponent{"Scripts/guard.lua", false, true};
    if (a.visual) a.visual->parts.push_back(VisualPart{"Lamp", "source", "Models/lamp.glb", "Materials/m.nova.mat.json",
                                                       {1, 2, 3}, {0, 90, 0}, {2, 2, 2}, true, {1, 0.5f, 0.25f}, 9.0f, 7.0f});
    a.variables.push_back(ActorVariable{"open_angle", "Open Angle", "deg", ActorVarType::Float, 95.0f, 0.0f, 180.0f});
    (void)a.graph.add_rule(ActorEvent::OnSignal, ActorCommand::EmitSignal, "alarm", 2.0f, 0.75f, 2u, true);
    a.graph.rules.back().filter_tag = "red";
    return a;
}

} // namespace

TEST_CASE("NOVA Actor IO: JSON reader matches the original line reader on every v2 file") {
    std::vector<ActorAsset> cases;
    for (auto id : builtin_actor_template_ids()) cases.push_back(make_actor_template(id));
    cases.push_back(make_full_actor());
    for (const auto& orig : cases) {
        const std::string text = serialize_actor_json(orig);
        ActorAsset via_json{};
        ActorAsset via_lines{};
        ActorLoadReport rep{};
        REQUIRE(deserialize_actor_json(text, via_json, &rep));
        REQUIRE(detail::deserialize_actor_lines(text, via_lines));
        CHECK(rep.used_json_parser);
        CHECK(rep.file_version == kActorFormatVersion);
        CHECK(serialize_actor_json(via_json) == serialize_actor_json(via_lines));
        CHECK(serialize_actor_json(via_json) == text); // lossless (at the writer's precision)
    }
}

TEST_CASE("NOVA Actor IO: reordered, re-indented hand-edited JSON loads correctly") {
    // Keys in a different order, one object spread over many lines, extra whitespace: the old line
    // reader cannot see most of this; the JSON reader must.
    const char* text = R"({
      "graph": [ { "ny": 30, "nx": 40, "cmd": "Open", "ev": "OnInteract", "rule": 4, "once": true } ],
      "components": [
        {
          "max_hp": 250,
          "comp": "health",
          "expl": true
        },
        { "comp": "interaction",
          "prompt": "Press E",
          "rad": 4.0 }
      ],
      "identity": { "template": "custom", "name": "HandMade" },
      "version": 2,
      "format": "NOVA_ACTOR"
    })";
    ActorAsset a{};
    ActorLoadReport rep{};
    REQUIRE(deserialize_actor_json(text, a, &rep));
    CHECK(rep.used_json_parser);
    CHECK(a.name == "HandMade");
    REQUIRE(a.health.has_value());
    CHECK(a.health->max_health == doctest::Approx(250.0f));
    CHECK(a.health->explosive);
    REQUIRE(a.interaction.has_value());
    CHECK(a.interaction->prompt == "Press E");
    CHECK(a.interaction->trigger_radius == doctest::Approx(4.0f));
    REQUIRE(a.graph.rules.size() == 1u);
    CHECK(a.graph.rules[0].id == 4u);
    CHECK(a.graph.rules[0].command == ActorCommand::Open);
    CHECK(a.graph.rules[0].one_shot);
}

TEST_CASE("NOVA Actor IO: unknown components and sections survive load -> save -> load") {
    ActorAsset a = make_actor_template("interactive_door");
    a.unknown_components.push_back(R"({"comp":"stealth.NoiseEmitter","radius":12,"tags":["a","b"]})");
    a.unknown_fields.emplace_back("plugin_data", R"({"com.qwerx.stealth":{"v":3}})");

    const std::string text = serialize_actor_json(a);
    ActorAsset loaded{};
    ActorLoadReport rep{};
    REQUIRE(deserialize_actor_json(text, loaded, &rep));
    CHECK(rep.unknown_components == 1u);
    CHECK(rep.unknown_fields == 1u);
    REQUIRE(loaded.unknown_components.size() == 1u);
    CHECK(loaded.unknown_components[0].find("stealth.NoiseEmitter") != std::string::npos);
    REQUIRE(loaded.unknown_fields.size() == 1u);
    CHECK(loaded.unknown_fields[0].first == "plugin_data");
    CHECK(serialize_actor_json(loaded) == text); // byte-identical second save
    CHECK(loaded.interaction.has_value());       // known data unaffected
}

TEST_CASE("NOVA Actor IO: newer file versions load best-effort and are reported") {
    std::string text = serialize_actor_json(make_actor_template("medkit_pickup"));
    const auto pos = text.find("\"version\": 2");
    REQUIRE(pos != std::string::npos);
    text.replace(pos, 12, "\"version\": 7");
    ActorAsset a{};
    ActorLoadReport rep{};
    REQUIRE(deserialize_actor_json(text, a, &rep));
    CHECK(rep.file_version == 7u);
    CHECK(rep.newer_than_build);
    CHECK(a.source_version == 7u);
    CHECK(a.interaction.has_value());
}

TEST_CASE("NOVA Actor IO: control characters in strings still produce valid, round-trippable JSON") {
    ActorAsset a = make_actor_template("keypad_switch");
    a.name = std::string("Tab\there") + '\x01' + "end";
    a.category = "Line\nBreak"; // newlines are stripped by design (single-line UI strings)
    ActorAsset back{};
    ActorLoadReport rep{};
    REQUIRE(deserialize_actor_json(serialize_actor_json(a), back, &rep));
    CHECK(rep.used_json_parser);
    CHECK(back.name == a.name);
    CHECK(back.category == "LineBreak");
}

TEST_CASE("NOVA Actor IO: corrupted input never crashes and reports a reason") {
    ActorAsset a{};
    ActorLoadReport rep{};
    CHECK_FALSE(deserialize_actor_json("", a, &rep));
    CHECK_FALSE(rep.error.empty());
    CHECK_FALSE(deserialize_actor_json("{\"format\": \"SOMETHING_ELSE\"}", a, &rep));
    CHECK_FALSE(rep.error.empty());
    CHECK_FALSE(deserialize_actor_json("\xff\xfe\x00garbage", a, &rep));

    // Deterministic fuzz: truncations, byte flips and type confusion of a real file.
    const std::string base = serialize_actor_json(make_full_actor());
    u32 seed = 0x9E3779B9u;
    auto next = [&seed]() { seed = seed * 1664525u + 1013904223u; return seed; };
    int loaded_ok = 0;
    for (int i = 0; i < 3000; ++i) {
        std::string m = base;
        const int edits = 1 + static_cast<int>(next() % 6u);
        for (int e = 0; e < edits; ++e) {
            const usize p = next() % m.size();
            switch (next() % 4u) {
                case 0: m[p] = static_cast<char>(next() & 0xFFu); break;
                case 1: m.erase(p, 1 + next() % 8u); break;
                case 2: m.insert(p, (next() & 1u) ? "\"x\"" : "[{]"); break;
                default: m.resize(p); break;
            }
            if (m.empty()) m = "{";
        }
        ActorAsset out{};
        if (deserialize_actor_json(m, out)) ++loaded_ok;
    }
    CHECK(loaded_ok > 0); // many mutations still parse; the point is that none crashed
}

#ifdef NOVA_TEST_ASSET_DIR
TEST_CASE("NOVA Actor IO: every shipped legacy prefab still loads") {
    const std::filesystem::path dir = std::filesystem::path(NOVA_TEST_ASSET_DIR) / "Prefabs";
    // Asset data is not part of the source tree; skip like the other asset-backed tests when absent.
    if (!std::filesystem::is_directory(dir)) return;
    int count = 0;
    std::error_code ec;
    for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
        const std::string fn = de.path().filename().string();
        if (!fn.ends_with(".nova.prefab.json")) continue;
        ActorAsset a{};
        ActorLoadReport rep{};
        INFO(fn);
        REQUIRE(load_actor_file(de.path(), a, &rep));
        CHECK_FALSE(rep.used_json_parser); // legacy format keeps its frozen migration path
        CHECK(a.visual.has_value());
        if (!a.template_id.empty()) {
            CHECK(a.component_count() >= 2u); // every starter role prefab hydrates its role template components
        }
        if (fn == "Enemy_Guard.nova.prefab.json") {
            CHECK(a.health.has_value());
            CHECK(a.animator.has_value());
            CHECK(a.ragdoll.has_value());
            CHECK(a.ai.has_value());
            CHECK(a.audio.has_value());
            CHECK(a.ui_widget.has_value());
            CHECK(!a.graph.rules.empty());
        }
        ++count;
    }
    CHECK(count >= 9);
}
#endif

// ---- Phase 4: instance overrides (asset vs instance) -----------------------------------------------------

TEST_CASE("NOVA Actor overrides: an asset edit reaches instances without wiping their own edits") {
    const ActorAsset base = make_actor_template("explosive_barrel");
    REQUIRE(base.health.has_value());
    REQUIRE(base.physics.has_value());

    ActorAsset inst = base;
    inst.health->max_health = 50.0f; // the level designer weakened this one barrel
    const auto ov = compute_property_overrides(base, inst);
    CHECK(ov.size() == 1u);
    CHECK(ov.has("health.max_hp"));

    ActorAsset next = base; // the asset author now changes health AND mass
    next.health->max_health = 200.0f;
    next.health->blast_radius = 14.0f;
    next.physics->mass = 99.0f;
    usize dropped = 99;
    const ActorAsset merged = apply_property_overrides(next, ov, &dropped);
    CHECK(dropped == 0u);
    CHECK(merged.health->max_health == doctest::Approx(50.0f));  // instance override kept
    CHECK(merged.health->blast_radius == doctest::Approx(14.0f)); // new asset value
    CHECK(merged.physics->mass == doctest::Approx(99.0f));        // new asset value
}

TEST_CASE("NOVA Actor overrides: identity, round trip and determinism") {
    for (auto id : builtin_actor_template_ids()) {
        const ActorAsset base = make_actor_template(id);
        INFO(std::string(id));
        CHECK(compute_property_overrides(base, base).empty());
        CHECK(serialize_actor_json(apply_property_overrides(base, {})) == serialize_actor_json(base));

        ActorAsset inst = base;
        if (inst.interaction) { inst.interaction->prompt = "Hold E"; inst.interaction->locked = !inst.interaction->locked; }
        if (inst.ai) inst.ai->scan_range += 7.0f;
        if (inst.visual) inst.visual->casts_shadow = !inst.visual->casts_shadow;
        const auto ov = compute_property_overrides(base, inst);
        // base + overrides reproduces the instance exactly
        CHECK(serialize_actor_json(apply_property_overrides(base, ov)) == serialize_actor_json(inst));
    }
}

TEST_CASE("NOVA Actor overrides: stale overrides are dropped safely, plugin components work") {
    ActorAsset base = make_actor_template("interactive_door");
    base.unknown_components.push_back(R"({"comp":"stealth.NoiseEmitter","radius":12.0})");
    ActorAsset inst = base;
    inst.unknown_components[0] = R"({"comp":"stealth.NoiseEmitter","radius":30.0})";
    inst.motion->open_amount = 120.0f;
    const auto ov = compute_property_overrides(base, inst);
    CHECK(ov.has("stealth.NoiseEmitter.radius"));
    CHECK(ov.has("motion.amt"));

    ActorAsset next = base;
    next.motion.reset(); // component removed from the asset: its override no longer applies
    usize dropped = 0;
    const ActorAsset merged = apply_property_overrides(next, ov, &dropped);
    CHECK(dropped == 1u);
    CHECK_FALSE(merged.motion.has_value());
    REQUIRE(merged.unknown_components.size() == 1u);
    CHECK(merged.unknown_components[0].find("30") != std::string::npos);

    ActorPropertyOverrides wrong{};
    wrong.values["motion.amt"] = "\"not a number\""; // type changed: ignore, don't corrupt
    wrong.values["nodot"] = "1";
    wrong.values["health.max_hp"] = "{broken";
    const ActorAsset safe = apply_property_overrides(base, wrong, &dropped);
    CHECK(dropped == 3u);
    CHECK(safe.motion->open_amount == doctest::Approx(base.motion->open_amount));
}

TEST_CASE("NOVA Actor overrides: compact text form round-trips and rejects garbage") {
    ActorPropertyOverrides ov{};
    ov.values["health.max_hp"] = "50.0";
    ov.values["interaction.prompt"] = "\"Open \\\"Vault\\\"\"";
    ov.values["ui.hp"] = "false";
    const std::string text = serialize_property_overrides(ov);
    ActorPropertyOverrides back{};
    REQUIRE(parse_property_overrides(text, back));
    CHECK(serialize_property_overrides(back) == text);
    CHECK(back.size() == 3u);
    CHECK_FALSE(parse_property_overrides("[1,2]", back));
    CHECK_FALSE(parse_property_overrides("{oops", back));
}

TEST_CASE("NOVA Actor AI: pawn asset reference round-trips and old files load without it") {
    ActorAsset a = make_actor_template("enemy_guard");
    REQUIRE(a.ai.has_value());
    CHECK(a.ai->pawn_asset.empty());
    a.ai->pawn_asset = "Pawns/Sniper \"Elite\".nova.pawn.json";
    ActorAsset back{};
    REQUIRE(deserialize_actor_json(serialize_actor_json(a), back));
    REQUIRE(back.ai.has_value());
    CHECK(back.ai->pawn_asset == a.ai->pawn_asset);

    ActorAsset old{};
    REQUIRE(deserialize_actor_json(R"({"format":"NOVA_ACTOR","version":1,"identity":{"name":"G"},"components":[{"comp":"ai","guard":true,"arc":60}]})", old));
    REQUIRE(old.ai.has_value());
    CHECK(old.ai->spawn_guard_on_play);
    CHECK(old.ai->pawn_asset.empty());
}

TEST_CASE("NOVA Actor Graph canvas: auto layout groups rules by trigger and keeps ids and order") {
    ActorGraph g;
    const u32 a = g.add_rule(ActorEvent::OnDamaged, ActorCommand::PlaySound, "hit");
    const u32 b = g.add_rule(ActorEvent::OnDeath, ActorCommand::Detonate);
    const u32 c = g.add_rule(ActorEvent::OnDamaged, ActorCommand::PlayFX, "sparks");
    // Everything stacked on one point, as in files written before the canvas.
    for (auto& r : g.rules) { r.node_x = 40.0f; r.node_y = 30.0f; }
    CHECK(g.has_overlapping_nodes());

    const auto trig = g.triggers_in_use();
    REQUIRE(trig.size() == 2u);
    CHECK(trig[0] == ActorEvent::OnDamaged);
    CHECK(trig[1] == ActorEvent::OnDeath);

    CHECK(g.auto_layout() == 3u);
    CHECK_FALSE(g.has_overlapping_nodes());
    REQUIRE(g.rules.size() == 3u);
    CHECK(g.rules[0].id == a);
    CHECK(g.rules[1].id == b);
    CHECK(g.rules[2].id == c);
    for (const auto& r : g.rules) CHECK(r.node_x == kGraphCommandColumnX);
    // OnDamaged group (a, c) is contiguous and above the OnDeath group (b).
    const auto* ra = g.find_rule(a);
    const auto* rb = g.find_rule(b);
    const auto* rc = g.find_rule(c);
    REQUIRE(ra); REQUIRE(rb); REQUIRE(rc);
    CHECK(rc->node_y - ra->node_y == doctest::Approx(kGraphRowStep));
    CHECK(rb->node_y > rc->node_y + kGraphRowStep);
    // Idempotent.
    CHECK(g.auto_layout() == 0u);
    CHECK(g.find_rule(9999u) == nullptr);
}

TEST_CASE("NOVA Actor Audio: slot lookup, file vs synth key, looping slots") {
    AudioComponent a{{{"hit", "ping_metal", 0.9f, 1.15f}, {"open", "Audio/door_open.WAV", 1.0f, 1.0f}, {"engine_loop", "Audio/hum.wav", 0.5f, 1.0f}}};
    REQUIRE(find_audio_slot(a, "open") != nullptr);
    CHECK(find_audio_slot(a, "open")->asset_path == "Audio/door_open.WAV");
    CHECK(find_audio_slot(a, "missing") == nullptr);
    CHECK(find_audio_slot(a, "Hit") == nullptr); // exact names, like the graph's PlaySound argument

    CHECK(is_audio_file_path("Audio/door_open.WAV"));
    CHECK(is_audio_file_path("x.wav"));
    CHECK_FALSE(is_audio_file_path("ping_metal"));
    CHECK_FALSE(is_audio_file_path(".wav"));
    CHECK(is_audio_file_path("music.ogg"));
    CHECK(is_audio_file_path("Audio/Theme.OGG"));
    CHECK_FALSE(is_audio_file_path("music.mp3"));
    CHECK_FALSE(is_audio_file_path(""));

    CHECK(audio_slot_loops("loop"));
    CHECK(audio_slot_loops("engine_loop"));
    CHECK_FALSE(audio_slot_loops("_loop"));
    CHECK_FALSE(audio_slot_loops("loops"));
    CHECK_FALSE(audio_slot_loops("hit"));
}

TEST_CASE("NOVA Actor Audio: slot bus survives save/load; music graph commands parse") {
    const auto dir = std::filesystem::temp_directory_path() / "nova_actor_audio_bus";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto path = dir / "Radio.nova.actor.json";

    ActorAsset a = make_actor_template("interactive_door");
    a.audio = AudioComponent{{{"song", "Audio/radio.ogg", 0.7f, 1.0f, "music"},
                              {"hit", "ping_metal", 1.0f, 1.0f, ""}}};
    REQUIRE(save_actor_file(path, a));
    ActorAsset loaded{};
    REQUIRE(load_actor_file(path, loaded));
    REQUIRE(loaded.audio.has_value());
    REQUIRE(loaded.audio->slots.size() == 2u);
    CHECK(loaded.audio->slots[0].asset_path == "Audio/radio.ogg");
    CHECK(loaded.audio->slots[0].bus == "music");
    CHECK(loaded.audio->slots[1].bus.empty()); // default bus is not written
    std::filesystem::remove_all(dir, ec);

    CHECK(parse_actor_command("PlayMusic") == ActorCommand::PlayMusic);
    CHECK(parse_actor_command("StopMusic") == ActorCommand::StopMusic);
    CHECK(actor_command_name(ActorCommand::PlayMusic) == "PlayMusic");
    CHECK(actor_command_name(ActorCommand::StopMusic) == "StopMusic");
}

TEST_CASE("NOVA Actor VFX: presets by name, slot lookup, starter slots resolve") {
    for (usize i = 0; i < static_cast<usize>(VfxPreset::Count); ++i) {
        const auto p = static_cast<VfxPreset>(i);
        CHECK(vfx_preset_from_name(vfx_preset_name(p)) == p);
    }
    CHECK(vfx_preset_from_name("debris") == VfxPreset::DebrisBurst); // short alias
    CHECK(vfx_preset_from_name("spark_shower") == VfxPreset::Count);
    CHECK(vfx_preset_from_name("") == VfxPreset::Count);
    CHECK(vfx_preset_name(VfxPreset::Count).empty());

    VfxComponent v{{{"hit", "crack_burst", 0.8f}, {"blast", "tnt_plume", 1.0f}}};
    REQUIRE(find_vfx_slot(v, "blast") != nullptr);
    CHECK(find_vfx_slot(v, "blast")->preset == "tnt_plume");
    CHECK(find_vfx_slot(v, "Blast") == nullptr);
    CHECK(find_vfx_slot(v, "smoke") == nullptr);

    // Every built-in template's VFX slots name a real preset, so PlayFX never silently falls back.
    for (std::string_view id : builtin_actor_template_ids()) {
        const ActorAsset a = make_actor_template(id);
        if (!a.vfx) continue;
        for (const auto& s : a.vfx->slots) {
            INFO(id, " / ", s.slot);
            CHECK(vfx_preset_from_name(s.preset) != VfxPreset::Count);
        }
    }
}

TEST_CASE("NOVA Actor UI Widget: names, authored defaults, Show/Hide/SetUiText") {
    CHECK(actor_widget_from_name("hp") == ActorWidget::HealthBar);
    CHECK(actor_widget_from_name("health") == ActorWidget::HealthBar);
    CHECK(actor_widget_from_name("interact") == ActorWidget::Prompt);
    CHECK(actor_widget_from_name("badge") == ActorWidget::AlertBadge);
    CHECK(actor_widget_from_name("text") == ActorWidget::Label);
    CHECK(actor_widget_from_name("HP") == ActorWidget::Count);
    CHECK(actor_widget_from_name("") == ActorWidget::Count);

    ActorWidgetState s = ActorWidgetState::from(UiWidgetComponent{true, false, true, {}});
    CHECK(s.is_shown(ActorWidget::Prompt));
    CHECK_FALSE(s.is_shown(ActorWidget::HealthBar));
    CHECK(s.is_shown(ActorWidget::AlertBadge));
    CHECK_FALSE(s.is_shown(ActorWidget::Label)); // no authored label
    CHECK_FALSE(s.is_shown(ActorWidget::Count));

    CHECK(s.set_shown("hp", true));
    CHECK(s.is_shown(ActorWidget::HealthBar));
    CHECK_FALSE(s.set_shown("healthbar", false)); // unknown: unchanged
    CHECK(s.is_shown(ActorWidget::HealthBar));
    CHECK(s.set_shown("", false));                // all
    for (usize i = 0; i < s.shown.size(); ++i) CHECK_FALSE(s.shown[i]);

    s.set_text("Armed");
    CHECK(s.label == "Armed");
    CHECK(s.is_shown(ActorWidget::Label));
    s.set_text("");
    CHECK_FALSE(s.is_shown(ActorWidget::Label));

    const ActorWidgetState lbl = ActorWidgetState::from(UiWidgetComponent{false, true, false, "Exit"});
    CHECK(lbl.is_shown(ActorWidget::Label));
    CHECK(lbl.label == "Exit");

    // Every HideWidget / ShowWidget argument in the starter templates names a real widget.
    for (std::string_view id : builtin_actor_template_ids()) {
        const ActorAsset a = make_actor_template(id);
        for (const auto& r : a.graph.rules) {
            if (r.command != ActorCommand::ShowWidget && r.command != ActorCommand::HideWidget) continue;
            INFO(id, " / ", r.command_arg_str);
            CHECK((r.command_arg_str.empty() || actor_widget_from_name(r.command_arg_str) != ActorWidget::Count));
        }
    }
}

TEST_CASE("NOVA Actor Graph conditions: names, evaluation, one-shots, chance, save -> load") {
    for (usize i = 0; i < static_cast<usize>(ActorCondition::Count); ++i) {
        const auto c = static_cast<ActorCondition>(i);
        CHECK(actor_condition_from_name(actor_condition_name(c)) == c);
    }
    CHECK(actor_condition_from_name("nope") == ActorCondition::None);
    CHECK(actor_condition_text(ActorCondition::HealthBelow, 30.0f) == "health < 30%");
    CHECK(actor_condition_text(ActorCondition::ValueAbove, 12.5f) == "value > 12.5");
    CHECK(actor_condition_text(ActorCondition::None, 0.0f).empty());
    CHECK(actor_condition_uses_value(ActorCondition::Chance));
    CHECK_FALSE(actor_condition_uses_value(ActorCondition::IsOpen));

    ActorGraph g;
    const u32 big = g.add_rule(ActorEvent::OnDamaged, ActorCommand::PlayFX, "debris", 0.0f, 0.0f, 0u, true);
    g.find_rule(big)->condition = ActorCondition::ValueAbove;
    g.find_rule(big)->condition_value = 20.0f;
    const u32 open = g.add_rule(ActorEvent::OnInteract, ActorCommand::Close);
    g.find_rule(open)->condition = ActorCondition::IsOpen;
    const u32 shut = g.add_rule(ActorEvent::OnInteract, ActorCommand::Open);
    g.find_rule(shut)->condition = ActorCondition::IsClosed;

    ActorGraphRuntime rt;
    std::vector<ActorCommandMessage> out;
    ActorEventMessage hit{ActorEvent::OnDamaged, {}, 5.0f};
    rt.on_event(g, hit, 0u, 0u, out);
    CHECK(out.empty());                        // 5 is not > 20: rule skipped...
    hit.value = 25.0f;
    rt.on_event(g, hit, 0u, 0u, out);
    REQUIRE(out.size() == 1u);                 // ...and its one-shot was not used up by the miss
    REQUIRE(rt.last_fired_rules().size() == 1u);
    CHECK(rt.last_fired_rules()[0] == big);
    CHECK(out[0].arg_str == "debris");
    out.clear();
    rt.on_event(g, hit, 0u, 0u, out);
    CHECK(out.empty());                        // one-shot now spent

    ActorStateSnapshot st{};
    st.is_open = true;
    rt.on_event(g, ActorEventMessage{ActorEvent::OnInteract}, 0u, 0u, out, &st);
    REQUIRE(out.size() == 1u);
    CHECK(out[0].command == ActorCommand::Close);
    out.clear();
    rt.on_event(g, ActorEventMessage{ActorEvent::OnInteract}, 0u, 0u, out); // null state: closed
    REQUIRE(out.size() == 1u);
    CHECK(out[0].command == ActorCommand::Open);

    // Chance: deterministic per session and close to its percentage.
    ActorGraph cg;
    const u32 cid = cg.add_rule(ActorEvent::OnHit, ActorCommand::PlaySound, "ricochet");
    cg.find_rule(cid)->condition = ActorCondition::Chance;
    cg.find_rule(cid)->condition_value = 25.0f;
    auto run = [&](ActorGraphRuntime& r) {
        std::vector<ActorCommandMessage> o;
        for (int i = 0; i < 2000; ++i) r.on_event(cg, ActorEventMessage{ActorEvent::OnHit}, 0u, 0u, o);
        return o.size();
    };
    ActorGraphRuntime r1, r2;
    const usize n1 = run(r1);
    CHECK(n1 == run(r2));
    CHECK(n1 > 400u);
    CHECK(n1 < 600u);
    r1.reset();
    CHECK(run(r1) == n1);
    cg.find_rule(cid)->condition_value = 0.0f;
    ActorGraphRuntime r0;
    CHECK(run(r0) == 0u);
    cg.find_rule(cid)->condition_value = 100.0f;
    CHECK(run(r0) == 2000u);

    // Save -> load keeps conditions; a rule without one writes no "cond" key.
    ActorAsset src = make_actor_template("explosive_barrel");
    src.graph.rules[0].condition = ActorCondition::HealthBelow;
    src.graph.rules[0].condition_value = 40.0f;
    const std::string json = serialize_actor_json(src);
    CHECK(json.find("\"cond\":\"health_below\"") != std::string::npos);
    usize conds = 0, at = 0;
    while ((at = json.find("\"cond\"", at)) != std::string::npos) { ++conds; ++at; }
    CHECK(conds == 1u);
    ActorAsset dst{};
    REQUIRE(deserialize_actor_json(json, dst));
    REQUIRE(dst.graph.rules.size() == src.graph.rules.size());
    CHECK(dst.graph.rules[0].condition == ActorCondition::HealthBelow);
    CHECK(dst.graph.rules[0].condition_value == doctest::Approx(40.0f));
    CHECK(dst.graph.rules[1].condition == ActorCondition::None);
}

TEST_CASE("NOVA Actor Graph canvas: node positions survive save -> load") {
    ActorAsset src = make_actor_template("explosive_barrel");
    (void)src.graph.auto_layout();
    src.graph.rules.front().node_x = 512.5f;
    src.graph.rules.front().node_y = -64.0f;
    ActorAsset dst{};
    REQUIRE(deserialize_actor_json(serialize_actor_json(src), dst));
    REQUIRE(dst.graph.rules.size() == src.graph.rules.size());
    for (usize i = 0; i < src.graph.rules.size(); ++i) {
        CHECK(dst.graph.rules[i].node_x == doctest::Approx(src.graph.rules[i].node_x));
        CHECK(dst.graph.rules[i].node_y == doctest::Approx(src.graph.rules[i].node_y));
    }
    CHECK_FALSE(dst.graph.has_overlapping_nodes());
}

TEST_CASE("NOVA Actor Graph: Target Player addresses the reserved player guid and survives save -> load") {
    ActorAsset a = make_actor_template("custom");
    a.graph.rules.clear();
    (void)a.graph.add_rule(ActorEvent::OnEnter, ActorCommand::Heal, "", 20.0f, 0.0f, kTargetSlotPlayer);
    ActorGraphRuntime rt;
    std::vector<ActorCommandMessage> out;
    ActorEventMessage ev{};
    ev.event = ActorEvent::OnEnter;
    rt.on_event(a.graph, ev, 11u, 12u, out);
    REQUIRE(out.size() == 1u);
    CHECK(out[0].command == ActorCommand::Heal);
    CHECK(out[0].target_guid == kPlayerActorGuid);

    const std::string json = serialize_actor_json(a);
    ActorAsset back{};
    REQUIRE(deserialize_actor_json(json, back));
    REQUIRE(back.graph.rules.size() == 1u);
    CHECK(back.graph.rules[0].target_slot == kTargetSlotPlayer);
}

TEST_CASE("NOVA Actor Graph: Var conditions and repeating timers survive save -> load") {
    ActorAsset a = make_actor_template("custom");
    a.graph.rules.clear();
    const u32 id = a.graph.add_rule(ActorEvent::OnTimer, ActorCommand::StartTimer, "tick", 2.0f);
    a.graph.find_rule(id)->timer_repeat = true;
    a.graph.find_rule(id)->condition = ActorCondition::VarEquals;
    a.graph.find_rule(id)->condition_var = "phase";
    a.graph.find_rule(id)->condition_value = 2.0f;
    CHECK(actor_condition_uses_var(ActorCondition::VarAbove));
    CHECK_FALSE(actor_condition_uses_var(ActorCondition::HealthBelow));
    CHECK(actor_condition_text(ActorCondition::VarEquals, 2.0f, "phase") == "phase = 2");
    CHECK(std::string(actor_command_name(ActorCommand::StartTimer)) == "StartTimer");
    CHECK(parse_actor_event("OnVarChanged") == ActorEvent::OnVarChanged);

    ActorAsset back{};
    REQUIRE(deserialize_actor_json(serialize_actor_json(a), back));
    REQUIRE(back.graph.rules.size() == 1u);
    const ActorGraphRule& r = back.graph.rules[0];
    CHECK(r.command == ActorCommand::StartTimer);
    CHECK(r.timer_repeat);
    CHECK(r.condition == ActorCondition::VarEquals);
    CHECK(r.condition_var == "phase");

    ActorVarMap vars{{"phase", 2.0f}};
    ActorStateSnapshot st{};
    st.vars = &vars;
    ActorGraphRuntime rt;
    std::vector<ActorCommandMessage> out;
    ActorEventMessage ev{};
    ev.event = ActorEvent::OnTimer;
    rt.on_event(back.graph, ev, 0u, 0u, out, &st);
    REQUIRE(out.size() == 1u);
    CHECK(out[0].repeat);
    vars["phase"] = 1.0f;
    out.clear();
    rt.on_event(back.graph, ev, 0u, 0u, out, &st);
    CHECK(out.empty());
}

TEST_CASE("NOVA Actor Graph: two conditions joined with AND / OR, saved and loaded") {
    ActorAsset a = make_actor_template("custom");
    a.graph.rules.clear();
    const u32 id = a.graph.add_rule(ActorEvent::OnInteract, ActorCommand::Open);
    ActorGraphRule& r = *a.graph.find_rule(id);
    r.condition = ActorCondition::VarAbove;
    r.condition_var = "keys";
    r.condition_value = 2.0f;
    r.condition2 = ActorCondition::IsLocked;
    CHECK(actor_rule_condition_text(r) == "keys > 2 AND is locked");

    ActorVarMap vars{{"keys", 3.0f}};
    ActorStateSnapshot st{};
    st.vars = &vars;
    st.is_locked = false;
    ActorGraphRuntime rt;
    ActorEventMessage ev{};
    ev.event = ActorEvent::OnInteract;
    CHECK_FALSE(rt.condition_passes(r, ev, st)); // AND: locked is false
    r.condition_or = true;
    CHECK(rt.condition_passes(r, ev, st));       // OR: keys > 2 is enough
    CHECK(actor_rule_condition_text(r) == "keys > 2 OR is locked");
    vars["keys"] = 0.0f;
    CHECK_FALSE(rt.condition_passes(r, ev, st));
    st.is_locked = true;
    CHECK(rt.condition_passes(r, ev, st));

    // Only the second condition set: it alone decides.
    ActorGraphRule only2 = r;
    only2.condition = ActorCondition::None;
    only2.condition2 = ActorCondition::IsOpen;
    st.is_open = false;
    CHECK_FALSE(rt.condition_passes(only2, ev, st));

    ActorAsset back{};
    REQUIRE(deserialize_actor_json(serialize_actor_json(a), back));
    REQUIRE(back.graph.rules.size() == 1u);
    CHECK(back.graph.rules[0].condition2 == ActorCondition::IsLocked);
    CHECK(back.graph.rules[0].condition_or);
    CHECK(back.graph.rules[0].condition_var == "keys");
    CHECK(parse_actor_command("SpawnActor") == ActorCommand::SpawnActor);
    CHECK(parse_actor_command("Teleport") == ActorCommand::Teleport);
    CHECK(parse_actor_command("RunLua") == ActorCommand::RunLua);
}

TEST_CASE("NOVA Actor AI: guard brain (perception, patrol path, flee) round-trips; old files keep defaults") {
    ActorAsset a = make_actor_template("enemy_guard");
    REQUIRE(a.ai.has_value());
    AiBrainSettings& b = a.ai->brain;
    CHECK(b == AiBrainSettings{});
    b.vision_range = 41.5f;
    b.vision_fov_deg = 200.0f;
    b.hearing_radius = 12.0f;
    b.reaction_time = 0.8f;
    b.health = 250.0f;
    b.damage = 14.0f;
    b.fire_range = 33.0f;
    b.accuracy_deg = 3.2f;
    b.search_time = 9.0f;
    b.memory_time = 5.0f;
    b.patrol_mode = AiPatrolMode::Path;
    b.patrol_wait = 0.5f;
    b.patrol_loop = false;
    b.patrol_points = {{1.0f, 0.0f, 2.0f}, {-3.25f, 0.5f, 4.0f}, {0.0f, 0.0f, -6.125f}};
    b.flee = true;
    b.flee_health = 0.3f;

    const std::string json = serialize_actor_json(a);
    ActorAsset back{};
    REQUIRE(deserialize_actor_json(json, back));
    REQUIRE(back.ai.has_value());
    CHECK(back.ai->brain == b);
    ActorAsset by_lines{};
    REQUIRE(detail::deserialize_actor_lines(json, by_lines));
    REQUIRE(by_lines.ai.has_value());
    CHECK(by_lines.ai->brain == b);

    ActorAsset old{};
    REQUIRE(deserialize_actor_json(R"({"format":"NOVA_ACTOR","version":1,"identity":{"name":"G"},"components":[{"comp":"ai","guard":true,"arc":60}]})", old));
    REQUIRE(old.ai.has_value());
    CHECK(old.ai->brain == AiBrainSettings{});
}

TEST_CASE("NOVA Actor AI: one-line brain text for levels and prefabs") {
    AiBrainSettings b{};
    b.patrol_mode = AiPatrolMode::Stand;
    b.flee = true;
    b.health = 75.0f;
    b.patrol_points = {{2.0f, 0.0f, 3.0f}};
    AiBrainSettings back{};
    back.patrol_points = {{9.0f, 9.0f, 9.0f}, {8.0f, 8.0f, 8.0f}};
    ai_brain_from_text(ai_brain_to_text(b), back);
    CHECK(back == b);
    AiBrainSettings none{};
    none.patrol_points = {{1.0f, 1.0f, 1.0f}};
    ai_brain_from_text(ai_brain_to_text(AiBrainSettings{}), none);
    CHECK(none.patrol_points.empty()); // a brain without points clears old ones
    // Garbage keeps defaults and never crashes
    AiBrainSettings junk{};
    ai_brain_from_text("vis= =3 mode=fly pts=1,2;x,,", junk);
    CHECK(junk.patrol_mode == AiPatrolMode::Wander);
    CHECK(junk.patrol_points.empty());
    CHECK(patrol_points_from_text("1,2,3;4,5,6;bad").size() == 2u);
    CHECK(patrol_mode_from_name(patrol_mode_name(AiPatrolMode::Path)) == AiPatrolMode::Path);
}
