#include "nova/scripting/script_engine.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::filesystem::path make_temp_script(const std::string& filename, std::string_view code) {
    const auto dir = std::filesystem::temp_directory_path() / "nova_scripting_tests";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto path = dir / filename;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << code;
    out.flush();
    return path;
}

} // namespace

TEST_CASE("scripting: sandbox strips dangerous os/io/dofile globals") {
    nova::scripting::ScriptEngine eng;
    std::string err;
    CHECK(eng.run_string("assert(os == nil and io == nil and dofile == nil and loadfile == nil)", &err));
    CHECK(err.empty());
    CHECK(eng.run_string("assert(math.sin(0) == 0 and string.upper('nova') == 'NOVA')", &err));
    CHECK(err.empty());
    // Syntax error is safely caught without crashing
    CHECK_FALSE(eng.run_string("function broken( end", &err));
    CHECK_FALSE(err.empty());
}

TEST_CASE("scripting: entity lifecycle, transform mutation, host callbacks & instant hot-reload") {
    nova::scripting::ScriptEngine eng;
    std::vector<std::string> logs;
    std::vector<std::string> toasts;
    int sounds_played = 0;

    nova::scripting::ScriptHostCallbacks cb{};
    cb.on_log = [&](std::string_view m) { logs.emplace_back(m); };
    cb.on_toast = [&](std::string_view m) { toasts.emplace_back(m); };
    cb.on_play_sound = [&](const nova::math::Vec3&, nova::f32) { ++sounds_played; };
    eng.set_callbacks(std::move(cb));

    const auto script_path = make_temp_script("test_mover.lua", R"(
function on_start(self)
    nova.log("started:" .. self.name)
    nova.toast("hello")
    nova.play_sound(self.position.x, self.position.y, self.position.z, 1.0)
end

function on_update(self, dt)
    self.position.y = self.position.y + 2.0 * dt
    self.rotation.y = self.rotation.y + 90.0 * dt
    self.light_intensity = 42.0
end
)");

    nova::scripting::ScriptEntityState ent{};
    ent.entity_uid = 1001u;
    ent.name = "TestOrb";
    ent.position = {1.0f, 0.0f, 2.0f};
    ent.rotation_deg = {0.0f, 0.0f, 0.0f};
    nova::scripting::ScriptInputState inp{};

    CHECK(eng.tick_entity(ent, script_path, {0, 0, 0}, inp, 0.5f, 0.5f, false));
    CHECK(ent.position.y == doctest::Approx(1.0f));
    CHECK(ent.rotation_deg.y == doctest::Approx(45.0f));
    CHECK(ent.light_intensity == doctest::Approx(42.0f));
    CHECK(logs.size() == 1u);
    CHECK(logs[0] == "started:TestOrb");
    CHECK(toasts.size() == 1u);
    CHECK(sounds_played == 1);

    // Second tick should NOT re-run on_start, only on_update
    CHECK(eng.tick_entity(ent, script_path, {0, 0, 0}, inp, 0.5f, 1.0f, false));
    CHECK(ent.position.y == doctest::Approx(2.0f));
    CHECK(logs.size() == 1u);

    // Live Hot-Reload: overwrite script on disk with bumped mtime!
    {
        std::ofstream out(script_path, std::ios::binary | std::ios::trunc);
        out << "function on_update(self, dt)\n    self.position.x = 99.0\nend\n";
        out.flush();
    }
    std::error_code ec;
    const auto bumped = std::filesystem::last_write_time(script_path, ec) + std::chrono::seconds(5);
    std::filesystem::last_write_time(script_path, bumped, ec);

    // Trigger hot-reload check (accumulates >= 0.25s)
    CHECK(eng.tick_entity(ent, script_path, {0, 0, 0}, inp, 0.30f, 1.30f, true));
    CHECK(ent.position.x == doctest::Approx(99.0f));
    const auto st = eng.status_of(1001u);
    CHECK(st.loaded);
    CHECK_FALSE(st.has_error);
    CHECK(st.reload_count >= 2u);

    std::filesystem::remove_all(script_path.parent_path(), ec);
}

TEST_CASE("scripting: all 6 built-in AI-ready Lua templates compile & execute cleanly") {
    nova::scripting::ScriptEngine eng;
    const nova::scripting::ScriptTemplate all_tpls[6] = {
        nova::scripting::ScriptTemplate::SpinHover,
        nova::scripting::ScriptTemplate::ProximityDoor,
        nova::scripting::ScriptTemplate::FlickerLight,
        nova::scripting::ScriptTemplate::LookAtPlayer,
        nova::scripting::ScriptTemplate::KeyPickup,
        nova::scripting::ScriptTemplate::RaycastShooter,
    };
    nova::scripting::ScriptInputState inp{};
    for (int i = 0; i < 6; ++i) {
        const auto p = make_temp_script(nova::scripting::ScriptEngine::template_filename(all_tpls[i]),
                                        nova::scripting::ScriptEngine::template_source(all_tpls[i]));
        nova::scripting::ScriptEntityState ent{};
        ent.entity_uid = static_cast<nova::u64>(2000 + i);
        ent.name = "TemplateEntity";
        ent.position = {0.0f, 1.0f, 0.0f};
        ent.light_intensity = 20.0f;
        CHECK(eng.tick_entity(ent, p, {2.0f, 1.0f, 2.0f}, inp, 0.016f, 1.0f, false));
        const auto st = eng.status_of(ent.entity_uid);
        CHECK(st.loaded);
        CHECK_FALSE(st.has_error);
    }
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::temp_directory_path() / "nova_scripting_tests", ec);
}

TEST_CASE("scripting: Lua Gameplay API v2 (input, raycast, physics, entities, vars, save/load)") {
    nova::scripting::ScriptEngine eng;
    const auto save_dir = std::filesystem::temp_directory_path() / "nova_scripting_saves_test";
    std::error_code ec;
    std::filesystem::remove_all(save_dir, ec);

    nova::f32 player_hp = 100.0f;
    nova::math::Vec3 player_pos{1.0f, 2.0f, 3.0f};
    nova::math::Vec3 last_impulse{};
    nova::f32 last_dmg = 0.0f;
    std::string last_scene{};
    bool spawned = false;
    bool destroyed = false;
    std::string last_var_key{};

    nova::scripting::ScriptHostCallbacks cb{};
    cb.is_key_down = [](std::string_view k) { return k == "W"; };
    cb.was_key_pressed = [](std::string_view k) { return k == "E"; };
    cb.raycast = [](const nova::math::Vec3& o, const nova::math::Vec3& d, nova::f32 max_d, nova::u64) {
        nova::scripting::ScriptRaycastHit h{};
        h.hit = true;
        h.entity_uid = 42;
        h.entity_name = "TargetBarrel";
        h.point = o + d * 5.0f;
        h.normal = {0.0f, 1.0f, 0.0f};
        h.distance = std::min(5.0f, max_d);
        return h;
    };
    cb.add_impulse = [&](nova::u64 uid, std::string_view, const nova::math::Vec3& imp) {
        if (uid != 42) return false;
        last_impulse = imp;
        return true;
    };
    cb.damage_entity = [&](nova::u64 uid, std::string_view, nova::f32 dmg, const nova::math::Vec3&, const nova::math::Vec3&) {
        if (uid != 42) return false;
        last_dmg = dmg;
        return true;
    };
    cb.find_entity = [](nova::u64, std::string_view name) -> std::optional<nova::scripting::ScriptEntityInfo> {
        if (name != "DoorA") return std::nullopt;
        nova::scripting::ScriptEntityInfo i{};
        i.entity_uid = 77;
        i.name = "DoorA";
        i.tag = "Door";
        i.position = {4.0f, 0.0f, -2.0f};
        return i;
    };
    cb.spawn_prefab = [&](std::string_view prefab, const nova::math::Vec3&, nova::f32) -> nova::u64 {
        spawned = (prefab == "Explosive_Barrel");
        return spawned ? 999u : 0u;
    };
    cb.destroy_entity = [&](nova::u64 uid, std::string_view) {
        destroyed = (uid == 999u);
        return destroyed;
    };
    cb.get_player_state = [&]() {
        nova::scripting::ScriptPlayerState ps{};
        ps.position = player_pos;
        ps.health = player_hp;
        ps.max_health = 100.0f;
        return ps;
    };
    cb.set_player_health = [&](nova::f32 hp) { player_hp = hp; };
    cb.damage_player = [&](nova::f32 amt) { player_hp -= amt; };
    cb.teleport_player = [&](const nova::math::Vec3& p) { player_pos = p; };
    cb.on_var_changed = [&](std::string_view k, const nova::scripting::ScriptVar&) { last_var_key = std::string(k); };
    cb.load_scene = [&](std::string_view sc) { last_scene = std::string(sc); return true; };
    cb.get_saves_dir = [&]() { return save_dir; };
    eng.set_callbacks(std::move(cb));

    std::string err;
    const char* code = R"(
        assert(nova.is_key_down("W") == true)
        assert(nova.is_key_down("Q") == false)
        assert(nova.was_key_pressed("E") == true)

        local hit = nova.raycast(0, 1, 0, 0, 0, -1, 50)
        assert(hit and hit.hit and hit.entity_id == 42 and hit.entity_name == "TargetBarrel")
        assert(nova.add_impulse(hit.entity_id, 10, 20, 30) == true)
        assert(nova.damage_entity(hit.entity_id, 25) == true)

        local door = nova.find_entity("DoorA")
        assert(door and door.id == 77 and door.tag == "Door")

        local spawned_id = nova.spawn_prefab("Explosive_Barrel", 1, 2, 3, 90)
        assert(spawned_id == 999)
        assert(nova.destroy_entity(spawned_id) == true)

        nova.damage_player(30)
        local hp, max_hp = nova.get_player_health()
        assert(hp == 70 and max_hp == 100)
        nova.heal_player(10)
        hp = nova.get_player_health()
        assert(hp == 80)
        nova.teleport_player(9, 8, 7)
        local px, py, pz = nova.get_player_pos()
        assert(px == 9 and py == 8 and pz == 7)

        nova.set_var("Score", 250)
        nova.set_var("HasKey", true)
        nova.set_var("Quest", "Escape")
        assert(nova.save_game("test_slot") == true)
        assert(nova.load_scene("Level_02") == true)
    )";
    CHECK(eng.run_string(code, &err));
    CHECK(err.empty());
    CHECK(last_impulse.y == doctest::Approx(20.0f));
    CHECK(last_dmg == doctest::Approx(25.0f));
    CHECK(spawned);
    CHECK(destroyed);
    CHECK(last_scene == "Level_02");
    CHECK(last_var_key == "Quest");

    // Reset vars + player state, then verify nova.load_game restores everything!
    eng.clear_vars();
    player_hp = 10.0f;
    player_pos = {0.0f, 0.0f, 0.0f};
    err.clear();
    const char* reload_code = R"(
        assert(nova.get_var("Score", -1) == -1)
        assert(nova.load_game("test_slot") == true)
        assert(nova.get_var("Score") == 250)
        assert(nova.get_var("HasKey") == true)
        assert(nova.get_var("Quest") == "Escape")
        local hp = nova.get_player_health()
        assert(hp == 80)
        local px, py, pz = nova.get_player_pos()
        assert(px == 9 and py == 8 and pz == 7)
    )";
    CHECK(eng.run_string(reload_code, &err));
    CHECK(err.empty());

    std::filesystem::remove_all(save_dir, ec);
}

// ---- Phase 0 regression guards -------------------------------------------------------------

TEST_CASE("scripting: bytecode loading paths (load / string.dump) are not reachable") {
    nova::scripting::ScriptEngine eng;
    std::string err;
    CHECK(eng.run_string("assert(load == nil and string.dump == nil and ('').dump == nil)", &err));
    CHECK(err.empty());
    // A script that tries to round-trip a function through bytecode fails cleanly.
    CHECK_FALSE(eng.run_string("local f = function() return 1 end; local b = string.dump(f); return load(b, nil, 'b')()", &err));
    CHECK_FALSE(err.empty());
}

TEST_CASE("scripting: memory budget turns a memory bomb into a script error") {
    nova::scripting::ScriptEngine eng;
    eng.set_memory_limit(8u * 1024u * 1024u);
    CHECK(eng.memory_used() > 0u);
    CHECK(eng.memory_used() < eng.memory_limit());

    std::string err;
    CHECK_FALSE(eng.run_string("local s = string.rep('x', 64 * 1024 * 1024)", &err));
    CHECK(err.find("memory") != std::string::npos);

    CHECK_FALSE(eng.run_string("local t = {} for i = 1, 1e9 do t[i] = {i, i, i} end", &err));
    CHECK_FALSE(err.empty());

    // The VM survives and keeps working after both failures.
    err.clear();
    CHECK(eng.run_string("assert(1 + 1 == 2)", &err));
    CHECK(err.empty());
    CHECK(eng.memory_used() <= eng.memory_limit());
}

TEST_CASE("scripting: nova.signal / nova.broadcast reach the Actor Graph bridge") {
    nova::scripting::ScriptEngine eng;
    struct Call {
        nova::u64 uid;
        std::string name;
        std::string tag;
        nova::f32 value;
    };
    std::vector<Call> calls;
    nova::scripting::ScriptHostCallbacks cb{};
    cb.actor_signal = [&](nova::u64 uid, std::string_view name, std::string_view tag, nova::f32 value) {
        calls.push_back({uid, std::string(name), std::string(tag), value});
        return name != "missing";
    };
    eng.set_callbacks(std::move(cb));
    std::string err;
    CHECK(eng.run_string("assert(nova.signal('Door', 'open', 2) == true)", &err));
    CHECK(eng.run_string("assert(nova.signal(42, 'ping') == true)", &err));
    CHECK(eng.run_string("assert(nova.signal('missing', 'x') == false)", &err));
    CHECK(eng.run_string("assert(nova.broadcast('alarm', 1.5) == true)", &err));
    CHECK(eng.run_string("assert(nova.signal(nil, 'x') == false)", &err)); // no target: not sent
    REQUIRE(calls.size() == 4u);
    CHECK(calls[0].name == "Door");
    CHECK(calls[0].tag == "open");
    CHECK(calls[0].value == doctest::Approx(2.0f));
    CHECK(calls[1].uid == 42u);
    CHECK(calls[1].value == 0.0f);
    CHECK(calls[3].uid == 0u);
    CHECK(calls[3].name.empty());
    CHECK(calls[3].tag == "alarm");
    CHECK_FALSE(eng.run_string("nova.signal('Door')", &err)); // tag is required
}

TEST_CASE("scripting: nova.play_music / stop_music / set_volume / get_volume reach the mixer") {
    nova::scripting::ScriptEngine eng;
    std::string music;
    nova::f32 music_fade = 0.0f, stop_fade = 0.0f, vol = 1.0f;
    std::string vol_bus;
    int stops = 0;
    nova::scripting::ScriptHostCallbacks cb{};
    cb.play_music = [&](std::string_view p, nova::f32 fade) {
        music = std::string(p);
        music_fade = fade;
        return !p.empty() && p != "missing.ogg";
    };
    cb.stop_music = [&](nova::f32 fade) { stop_fade = fade; ++stops; };
    cb.set_volume = [&](std::string_view bus, nova::f32 v) {
        if (bus != "music" && bus != "master") return false;
        vol_bus = std::string(bus);
        vol = v;
        return true;
    };
    cb.get_volume = [&](std::string_view bus, nova::f32& out) {
        if (bus != vol_bus) return false;
        out = vol;
        return true;
    };
    eng.set_callbacks(std::move(cb));
    std::string err;
    CHECK(eng.run_string(R"(
        assert(nova.play_music("Music/theme.ogg", 2.5) == true)
        assert(nova.play_music("missing.ogg") == false)
        nova.stop_music(0.75)
        assert(nova.set_volume("music", 0.4) == true)
        assert(nova.set_volume("banana", 1) == false)
        assert(math.abs(nova.get_volume("music") - 0.4) < 1e-5)
        assert(nova.get_volume("sfx") == nil)
    )", &err));
    CHECK(err.empty());
    CHECK(music == "missing.ogg");
    CHECK(music_fade < 0.0f); // fade omitted = host default
    CHECK(stops == 1);
    CHECK(stop_fade == doctest::Approx(0.75f));
    CHECK(vol == doctest::Approx(0.4f));
}
