// Unit tests for Phase I.2 (Particle FX), I.3 (Cutscene Sequencer), I.4 (Localization + Lua),
// Studio Logic Debugger (ActorRuntime breakpoints/traces/timers), and Phase J (Zstd .npak,
// Crash Reporter, World Partition Streaming + 64x36 Occlusion + Auto-LOD + Async I/O Prefetch).

#include "nova/core/crash_reporter.hpp"
#include "nova/core/pak_archive.hpp"
#include "nova/renderer/web_ui.hpp"
#include "nova/gameplay/actor/cutscene_asset.hpp"
#include "nova/gameplay/actor/localization.hpp"
#include "nova/gameplay/actor/vfx_asset.hpp"
#include "nova/scripting/script_engine.hpp"
#include "nova/world/actor_runtime.hpp"
#include "nova/world/event_bus.hpp"
#include "nova/world/world_streaming.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace nova;
using namespace nova::gameplay::actor;

namespace {

std::filesystem::path make_temp_dir(const char* name) {
    const auto dir = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

void write_bytes_file(const std::filesystem::path& p, const std::vector<u8>& data) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

void write_text_file(const std::filesystem::path& p, std::string_view text) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

} // namespace

// -----------------------------------------------------------------------------
// Phase I.2: Data-Driven Particle FX Assets (.nova.fx.json)
// -----------------------------------------------------------------------------
TEST_CASE("Phase I.2 ParticleFX: starter templates and JSON round-trip") {
    for (u8 i = 0; i < static_cast<u8>(VfxStarterTemplate::Count); ++i) {
        const auto t = static_cast<VfxStarterTemplate>(i);
        CHECK(std::string(vfx_starter_name(t)).size() > 0u);
        const ParticleFxAsset fx = make_vfx_starter(t);
        CHECK_FALSE(fx.name.empty());
        CHECK((fx.billow.count > 0u || fx.chips.count > 0u));
    }

    const ParticleFxAsset from_preset = make_vfx_from_preset(VfxPreset::TntPlume);
    CHECK(from_preset.billow.shockwave_ring);

    const auto dir = make_temp_dir("nova_vfx_asset_test");
    const auto file = dir / "plasma_custom.nova.fx.json";

    ParticleFxAsset src = make_vfx_starter(VfxStarterTemplate::PlasmaBurst);
    src.name = "Plasma_Overdrive";
    src.loop = true;
    src.loop_interval = 0.75f;
    src.billow.count = 14u;
    src.billow.shockwave_ring = true;
    src.billow.ring_r1 = 9.5f;
    src.billow.tint = {0.15f, 0.85f, 1.0f};
    src.chips.count = 22u;
    src.chips.scale_max = 0.14f;

    std::string err;
    REQUIRE_MESSAGE(save_vfx_asset(file, src, &err), err);

    ParticleFxAsset loaded{};
    REQUIRE_MESSAGE(load_vfx_asset(file, loaded, &err), err);
    CHECK(loaded.name == src.name);
    CHECK(loaded.loop == true);
    CHECK(loaded.loop_interval == doctest::Approx(0.75f));
    CHECK(loaded.billow.count == 14u);
    CHECK(loaded.billow.shockwave_ring == true);
    CHECK(loaded.billow.ring_r1 == doctest::Approx(9.5f));
    CHECK(loaded.billow.tint.y == doctest::Approx(0.85f));
    CHECK(loaded.chips.count == 22u);
    CHECK(loaded.chips.scale_max == doctest::Approx(0.14f));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// -----------------------------------------------------------------------------
// Phase I.3: Multi-Camera & Cutscene Sequencer (.nova.cutscene.json)
// -----------------------------------------------------------------------------
TEST_CASE("Phase I.3 Cutscene: multi-track JSON round-trip") {
    const auto dir = make_temp_dir("nova_cutscene_asset_test");
    const auto file = dir / "intro_seq.nova.cutscene.json";

    CutsceneAsset src{};
    src.name = "Intro_Sequence";
    src.duration_sec = 14.5f;
    src.loop = false;
    src.letterbox = true;

    CutsceneCameraShot shot1{};
    shot1.camera_name = "Cam_Hero";
    shot1.start_sec = 0.0f;
    shot1.duration_sec = 6.0f;
    shot1.blend_sec = 0.75f;
    shot1.focal_mm = 50.0f;
    shot1.fallback_pos = {1.5f, 2.25f, -4.0f};
    shot1.fallback_rot_deg = {-10.0f, 45.0f, 0.0f};
    src.camera_shots.push_back(shot1);

    CutsceneAnimCue anim{};
    anim.time_sec = 1.2f;
    anim.target_actor = "Enemy_Guard";
    anim.clip_or_state = "Aim";
    src.anim_cues.push_back(anim);

    CutsceneAudioCue aud{};
    aud.time_sec = 0.5f;
    aud.audio_path = "Audio/intro_voice.wav";
    aud.volume = 0.85f;
    src.audio_cues.push_back(aud);

    CutsceneEventCue ev{};
    ev.time_sec = 3.0f;
    ev.signal_tag = "gate.open";
    ev.fx_spec = "fx/plasma_custom.nova.fx.json";
    ev.value = 2.0f;
    ev.subtitle = "@sub.intro.01";
    ev.subtitle_dur = 3.5f;
    src.event_cues.push_back(ev);

    std::string err;
    REQUIRE_MESSAGE(save_cutscene_asset(file, src, &err), err);

    CutsceneAsset loaded{};
    REQUIRE_MESSAGE(load_cutscene_asset(file, loaded, &err), err);
    CHECK(loaded.name == "Intro_Sequence");
    CHECK(loaded.duration_sec == doctest::Approx(14.5f));
    CHECK(loaded.letterbox == true);
    REQUIRE(loaded.camera_shots.size() == 1u);
    CHECK(loaded.camera_shots[0].camera_name == "Cam_Hero");
    CHECK(loaded.camera_shots[0].blend_sec == doctest::Approx(0.75f));
    CHECK(loaded.camera_shots[0].focal_mm == doctest::Approx(50.0f));
    CHECK(loaded.camera_shots[0].fallback_pos.z == doctest::Approx(-4.0f));
    REQUIRE(loaded.anim_cues.size() == 1u);
    CHECK(loaded.anim_cues[0].target_actor == "Enemy_Guard");
    CHECK(loaded.anim_cues[0].clip_or_state == "Aim");
    REQUIRE(loaded.audio_cues.size() == 1u);
    CHECK(loaded.audio_cues[0].audio_path == "Audio/intro_voice.wav");
    CHECK(loaded.audio_cues[0].volume == doctest::Approx(0.85f));
    REQUIRE(loaded.event_cues.size() == 1u);
    CHECK(loaded.event_cues[0].signal_tag == "gate.open");
    CHECK(loaded.event_cues[0].subtitle == "@sub.intro.01");

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// -----------------------------------------------------------------------------
// Phase I.4: Localization String Tables + Lua Bridge
// -----------------------------------------------------------------------------
TEST_CASE("Phase I.4 Localization: lookup, fallback, @key resolve, JSON round-trip and Lua bridge") {
    LocalizationTable tbl;
    tbl.set_text("hud.title", "en", "NOVA Mission");
    tbl.set_text("hud.title", "ar", "مهمة نوفا");
    tbl.set_text("hud.only_en", "en", "Fallback Only");

    tbl.set_locale("ar");
    CHECK(tbl.locale() == "ar");
    CHECK(tbl.lookup("hud.title") == "مهمة نوفا");
    CHECK(tbl.lookup("hud.only_en") == "Fallback Only");
    CHECK(tbl.resolve("@hud.title") == "مهمة نوفا");
    CHECK(tbl.resolve("loc:hud.only_en") == "Fallback Only");
    CHECK(tbl.resolve("Plain Text") == "Plain Text");

    const auto dir = make_temp_dir("nova_loc_table_test");
    const auto file = dir / "strings.nova.loc.json";
    std::string err;
    REQUIRE_MESSAGE(save_loc_table(file, tbl, &err), err);

    LocalizationTable loaded;
    REQUIRE_MESSAGE(load_loc_table(file, loaded, &err), err);
    CHECK(loaded.locale() == "ar");
    CHECK(loaded.lookup("hud.title") == "مهمة نوفا");
    CHECK(loaded.lookup_for("hud.title", "en") == "NOVA Mission");

    // Lua bridge: nova.loc, nova.set_locale, nova.get_locale
    nova::scripting::ScriptEngine lua;
    nova::scripting::ScriptHostCallbacks cb{};
    cb.localize = [&](std::string_view k) { return loaded.lookup(k); };
    cb.set_locale = [&](std::string_view code) { loaded.set_locale(code); };
    cb.get_locale = [&]() { return loaded.locale(); };
    lua.set_callbacks(std::move(cb));

    CHECK(lua.run_string(R"(
        assert(nova.get_locale() == "ar")
        assert(nova.loc("hud.only_en") == "Fallback Only")
        nova.set_locale("en")
        assert(nova.get_locale() == "en")
        assert(nova.loc("hud.title") == "NOVA Mission")
    )", &err));
    CHECK(err.empty());
    CHECK(loaded.locale() == "en");

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// -----------------------------------------------------------------------------
// Studio Logic Debugger: ActorRuntime Breakpoints, Live Trace & Timer Snapshots
// -----------------------------------------------------------------------------
TEST_CASE("Studio Debugger: ActorRuntime breakpoints, trace listener & timer snapshots") {
    nova::world::EventBus bus;
    nova::world::ActorRuntime rt(bus);

    auto asset = std::make_shared<ActorAsset>();
    asset->name = "DebugDoor";

    const u32 rule_id = asset->graph.add_rule(ActorEvent::OnInteract, ActorCommand::StartTimer, "door_close", 2.0f);

    const nova::world::PersistentId door_id = 1001u;
    REQUIRE(rt.spawn(door_id, asset));

    rt.set_breakpoint(door_id, rule_id, true);
    CHECK(rt.has_breakpoint(door_id, rule_id));
    CHECK(rt.breakpoints().size() == 1u);

    std::vector<nova::world::ActorRuntime::RuleTrace> traces;
    rt.set_trace_listener([&](const nova::world::ActorRuntime::RuleTrace& tr) {
        traces.push_back(tr);
    });

    nova::world::Event ev{};
    ev.key = nova::world::actor_event_key(ActorEvent::OnInteract);
    ev.source = 7u;
    ev.target = door_id;
    bus.publish(ev);
    (void)bus.dispatch();

    REQUIRE(traces.size() == 1u);
    CHECK(traces[0].actor_id == door_id);
    CHECK(traces[0].rule_id == rule_id);
    CHECK(traces[0].trigger == ActorEvent::OnInteract);
    CHECK(traces[0].command == ActorCommand::StartTimer);
    CHECK(traces[0].hit_breakpoint == true);

    const auto timers = rt.timer_snapshots();
    REQUIRE(timers.size() == 1u);
    CHECK(timers[0].owner == door_id);
    CHECK(timers[0].name == "door_close");
    CHECK(timers[0].period == doctest::Approx(2.0f));

    rt.clear_breakpoints();
    CHECK_FALSE(rt.has_breakpoint(door_id, rule_id));
}

// -----------------------------------------------------------------------------
// Phase J: Zstd .npak Packed Asset Archive & Crash Reporter
// -----------------------------------------------------------------------------
TEST_CASE("Phase J PakArchive: Zstd pack, mount, normalize, read & integrity check") {
    const auto dir = make_temp_dir("nova_pak_test");
    const auto src_dir = dir / "assets_src";
    const auto pak_path = dir / "assets.npak";

    std::string big_json;
    for (int i = 0; i < 400; ++i) big_json += "{\"entity\":\"building_wall\",\"lod\":0,\"mesh\":\"concrete\"}\n";
    write_text_file(src_dir / "scenes" / "city.json", big_json);

    std::vector<u8> ntex_stub(2048u);
    for (usize i = 0; i < ntex_stub.size(); ++i) ntex_stub[i] = static_cast<u8>((i * 37u) & 0xFFu);
    write_bytes_file(src_dir / "tex_cache_v1" / "deadbeef00112233.ntex", ntex_stub);
    write_text_file(src_dir / "localization" / "en.txt", "hello world");

    const auto stats = nova::pak::pack_directory(src_dir, pak_path, 3);
    REQUIRE_MESSAGE(stats.ok, stats.error);
    CHECK(stats.files_packed == 3u);
    CHECK(stats.raw_bytes > 0u);
    CHECK(stats.packed_bytes < stats.raw_bytes); // Zstd must significantly compress the repeated JSON

    nova::pak::PakArchive pak;
    const auto mounted = pak.mount(pak_path);
    REQUIRE_MESSAGE(mounted.has_value(), (mounted ? std::string{} : mounted.error().describe()));
    CHECK(pak.is_mounted());
    CHECK(pak.entry_count() == 3u);
    CHECK(pak.exists("scenes/city.json"));
    CHECK(pak.exists("scenes\\city.json")); // backslash normalization
    CHECK(pak.exists("tex_cache_v1/deadbeef00112233.ntex"));
    CHECK_FALSE(pak.exists("missing/file.bin"));

    const auto read_json = pak.read_file("scenes/city.json");
    REQUIRE(read_json.has_value());
    CHECK(std::string(read_json->begin(), read_json->end()) == big_json);

    const auto read_ntex = pak.read_file("tex_cache_v1/deadbeef00112233.ntex");
    REQUIRE(read_ntex.has_value());
    CHECK(*read_ntex == ntex_stub);

    const auto missing = pak.read_file("missing/file.bin");
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == nova::Errc::NotFound);
    CHECK(missing.error().context == "missing/file.bin");

    pak.unmount();
    CHECK_FALSE(pak.is_mounted());

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Phase J CrashReporter: diagnostic snapshot writes report to crash directory") {
    const auto dir = make_temp_dir("nova_crash_diag_test");
    nova::crash::install_crash_handler(dir, "NOVA Test Runner");
    CHECK(nova::crash::crash_directory() == dir);

    const auto report = nova::crash::write_diagnostic_snapshot("GPU=TestVulkan\nVisible=42\n");
    REQUIRE(std::filesystem::exists(report));
    std::ifstream in(report);
    const std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(body.find("GPU=TestVulkan") != std::string::npos);
    CHECK(body.find("Visible=42") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// -----------------------------------------------------------------------------
// Phase J: World Partition Streaming, 64x36 Software Occlusion, Auto-LOD & Async I/O
// -----------------------------------------------------------------------------
TEST_CASE("Phase J WorldStreaming: grid hysteresis, occlusion culling, sub-pixel culling, auto-LOD & async prefetch") {
    const auto dir = make_temp_dir("nova_streaming_test");
    const auto assets_dir = dir / "assets";
    write_text_file(assets_dir / "meshes" / "house_a.bin", "MESH_BYTES_HOUSE_A_1234567890");

    nova::world::WorldStreamingSystem ws;
    ws.set_assets_root(assets_dir);
    ws.config.enabled = true;
    ws.config.cell_size_m = 40.0f;
    ws.config.load_radius_m = 60.0f;
    ws.config.unload_margin_m = 20.0f;
    ws.config.occlusion_culling = true;
    ws.config.screen_size_culling = true;
    ws.config.min_screen_px = 4.0f;
    ws.config.async_disk_prefetch = true;
    ws.config.prefetch_margin_m = 30.0f;

    const math::Vec3 cam_pos{0.0f, 2.0f, 0.0f};
    const math::Mat4 view = math::look_at(cam_pos, {0.0f, 2.0f, -10.0f}, {0.0f, 1.0f, 0.0f});
    const f32 fov_y = math::radians(60.0f);
    const math::Mat4 proj = math::perspective(fov_y, 16.0f / 9.0f, 0.1f, 500.0f);
    const math::Mat4 vp = proj * view;

    std::vector<nova::world::StreamingItemProxy> items;
    // 0: Large opaque concrete wall right in front of camera (z = -6)
    items.push_back({0u, {0.0f, 2.0f, -6.0f}, {6.0f, 5.0f, 0.5f}, 7.8f, false, true, "meshes/house_a.bin"});
    // 1: Small crate completely hidden behind the wall (z = -16)
    items.push_back({1u, {0.0f, 1.5f, -16.0f}, {0.4f, 0.4f, 0.4f}, 0.7f, false, false, ""});
    // 2: Unoccluded prop off to the right (x = +10, z = -12)
    items.push_back({2u, {10.0f, 2.0f, -12.0f}, {0.8f, 0.8f, 0.8f}, 1.4f, false, false, ""});
    // 3: Distant prop way outside load_radius_m (z = -220) -> streamed out
    items.push_back({3u, {0.0f, 2.0f, -220.0f}, {1.0f, 1.0f, 1.0f}, 1.7f, false, false, ""});
    // 4: Distant landmark with always_loaded = true (z = -240) -> stays visible
    items.push_back({4u, {40.0f, 20.0f, -240.0f}, {12.0f, 20.0f, 12.0f}, 26.0f, true, false, ""});
    // 5: Tiny pebble inside loaded cell (z = -35, radius = 0.02m -> ~0.7px) -> sub-pixel culled
    items.push_back({5u, {10.0f, 2.0f, -35.0f}, {0.015f, 0.015f, 0.015f}, 0.02f, false, false, ""});

    std::vector<u8> vis;
    ws.evaluate(cam_pos, vp, 1280.0f, 720.0f, fov_y, items, vis);

    REQUIRE(vis.size() == items.size());
    CHECK(vis[0] == 1u); // Wall itself is visible
    CHECK(vis[1] == 0u); // Hidden behind wall -> occluded!
    CHECK(vis[2] == 1u); // Off to the side -> visible!
    CHECK(vis[3] == 0u); // Far beyond load radius -> streamed out!
    CHECK(vis[4] == 1u); // Always-loaded landmark -> visible!
    CHECK(vis[5] == 0u); // Tiny distant pebble -> screen-size culled!

    CHECK(ws.stats().occluders_rasterized >= 1u);
    CHECK(ws.stats().occluded_culled >= 1u);
    CHECK(ws.stats().streamed_out >= 1u);
    CHECK(ws.stats().screen_size_culled >= 1u);

    // Wait briefly for background async I/O thread to finish prefetching "meshes/house_a.bin"
    std::vector<u8> prefetched;
    bool got_async = false;
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (ws.fetch_prefetched_bytes("meshes/house_a.bin", prefetched)) {
            got_async = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(got_async);
    CHECK(std::string(prefetched.begin(), prefetched.end()) == "MESH_BYTES_HOUSE_A_1234567890");

    // Auto-LOD budget controller
    ws.config.auto_lod_budget = true;
    ws.config.target_fps = 60.0f;
    const f32 raised = ws.step_auto_lod(2.0f, 28.0, 0.016f);  // heavy GPU frame -> relax LOD error up
    const f32 lowered = ws.step_auto_lod(4.0f, 8.0, 0.016f);  // fast GPU frame -> sharpen LOD error down
    CHECK(raised > 2.0f);
    CHECK(lowered < 4.0f);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}


TEST_CASE("WebUI Step 1: TextInput bindings, RadialBar, Layout Undo & save_manifest") {
    const auto dir = make_temp_dir("nova_webui_step1");
    const auto manifest_path = dir / "test_hud.nui.json";

    // 1. String binding + dynamic string_setter
    nova::renderer::WebUiBindings bindings;
    std::string player_name = "Warden";
    bindings.bind_string("player.name", [&]() { return player_name; },
                         [&](std::string_view v) { player_name = std::string(v); });
    std::string got;
    REQUIRE(bindings.eval_string("player.name", got));
    CHECK(got == "Warden");
    CHECK(bindings.set_string("player.name", "NovaPilot"));
    CHECK(player_name == "NovaPilot");
    CHECK(bindings.eval_text("player.name") == "NovaPilot");

    std::unordered_map<std::string, std::string> dyn_vars;
    bindings.string_setter = [&](std::string_view id, std::string_view val) {
        dyn_vars[std::string(id)] = std::string(val);
        return true;
    };
    bindings.text_resolver = [&](std::string_view id, std::string& out) {
        if (auto it = dyn_vars.find(std::string(id)); it != dyn_vars.end()) {
            out = it->second;
            return true;
        }
        return false;
    };
    CHECK(bindings.set_string("bp.ClanTag", "NOVA"));
    CHECK(bindings.eval_string("bp.ClanTag", got));
    CHECK(got == "NOVA");

    // 2. Add RadialBar + TextInput widgets, edit layout, undo, and save_manifest()
    nova::renderer::WebUiRuntime ui_rt;
    nova::renderer::WebUiRuntime::Widget rw{};
    rw.id = "stamina_ring";
    rw.panel = "main";
    rw.kind = nova::renderer::WebUiRuntime::WidgetKind::RadialBar;
    rw.x = 1700.0f; rw.y = 880.0f; rw.w = 120.0f; rw.h = 120.0f;
    rw.anchor_x = 1.0f; rw.anchor_y = 1.0f;
    rw.bind = "pawn.stamina01";
    rw.ring_thickness = 10.0f;
    rw.start_angle_deg = -90.0f;
    rw.show_value = true;
    const int ri = ui_rt.add_widget(rw);
    CHECK(ri == 0);
    CHECK(ui_rt.layout_dirty());

    nova::renderer::WebUiRuntime::Widget iw{};
    iw.id = "name_input";
    iw.panel = "main";
    iw.kind = nova::renderer::WebUiRuntime::WidgetKind::TextInput;
    iw.x = 760.0f; iw.y = 860.0f; iw.w = 400.0f; iw.h = 44.0f;
    iw.anchor_x = 0.5f; iw.anchor_y = 1.0f;
    iw.bind = "player.name";
    iw.placeholder = "Enter callsign...";
    iw.max_length = 32;
    const int ii = ui_rt.add_widget(iw);
    CHECK(ii == 1);
    CHECK(ui_rt.widget_count() == 2u);

    // Move + undo verification
    ui_rt.push_layout_undo();
    REQUIRE(ui_rt.widget_mut(ri) != nullptr);
    ui_rt.widget_mut(ri)->x = 1520.0f;
    CHECK(ui_rt.widget_mut(ri)->x == doctest::Approx(1520.0f));
    REQUIRE(ui_rt.undo_layout_edit());
    CHECK(ui_rt.widget_mut(ri)->x == doctest::Approx(1700.0f));

    // Save manifest JSON & verify new kinds/fields are serialized cleanly
    REQUIRE(ui_rt.save_manifest(manifest_path.string()));
    std::ifstream mf(manifest_path, std::ios::binary);
    REQUIRE(mf.good());
    const std::string saved((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    CHECK(saved.find("\"kind\": \"radial\"") != std::string::npos);
    CHECK(saved.find("\"kind\": \"input\"") != std::string::npos);
    CHECK(saved.find("\"placeholder\": \"Enter callsign...\"") != std::string::npos);
    CHECK(saved.find("\"thickness\": 10") != std::string::npos);
    CHECK(saved.find("\"anchor_x\": 1") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}


TEST_CASE("WebUI Step 2: Grid/ScrollList bindings, swap, Minimap/ViewportTex & manifest save") {
    const auto dir = make_temp_dir("nova_webui_step2");
    const auto manifest_path = dir / "inventory_hud.nui.json";

    // 1. Dynamic ListBinding + click & drag-swap callbacks
    nova::renderer::WebUiBindings bindings;
    std::vector<nova::renderer::WebUiBindings::ListItem> inv{
        {"sword", "Blade", "Melee weapon", "EQ", "", {0.96f, 0.74f, 0.28f, 1.0f}, 0.85f, true, false},
        {"potion", "Health Flask", "+50 HP", "x3", "", {0.26f, 0.88f, 0.56f, 1.0f}, -1.0f, false, false},
    };
    int clicked_idx = -1;
    bindings.bind_list(
        "inventory",
        [&]() { return inv; },
        [&](int idx, const nova::renderer::WebUiBindings::ListItem&) { clicked_idx = idx; },
        [&](int a, int b) { std::swap(inv[static_cast<usize>(a)], inv[static_cast<usize>(b)]); });

    const auto* lb = bindings.find_list("inventory");
    REQUIRE(lb != nullptr);
    REQUIRE(lb->get().size() == 2u);
    lb->on_click(1, inv[1]);
    CHECK(clicked_idx == 1);
    lb->on_swap(0, 1);
    CHECK(inv[0].id == "potion");
    CHECK(inv[1].id == "sword");

    // 2. Texture binding for ViewportTex
    nova::rhi::TextureHandle dummy_tex{42u};
    bindings.bind_texture("cctv_cam", [&]() { return dummy_tex; });
    CHECK(bindings.eval_texture("cctv_cam").id == 42u);

    // 3. Add Grid + ViewportTex/Minimap widgets & verify manifest serialization
    nova::renderer::WebUiRuntime ui_rt;
    nova::renderer::WebUiRuntime::Widget gw{};
    gw.id = "inv_grid";
    gw.panel = "main";
    gw.kind = nova::renderer::WebUiRuntime::WidgetKind::Grid;
    gw.x = 1320.0f; gw.y = 540.0f; gw.w = 540.0f; gw.h = 300.0f;
    gw.anchor_x = 1.0f; gw.anchor_y = 1.0f;
    gw.bind = "inventory";
    gw.grid_cols = 4;
    gw.cell_h = 72.0f;
    gw.item_gap = 8.0f;
    gw.allow_drag_swap = true;
    CHECK(ui_rt.add_widget(gw) == 0);

    nova::renderer::WebUiRuntime::Widget mw{};
    mw.id = "hud_minimap";
    mw.panel = "main";
    mw.kind = nova::renderer::WebUiRuntime::WidgetKind::ViewportTex;
    mw.x = 1690.0f; mw.y = 30.0f; mw.w = 200.0f; mw.h = 200.0f;
    mw.anchor_x = 1.0f; mw.anchor_y = 0.0f;
    mw.bind = "minimap";
    mw.minimap_range_m = 60.0f;
    mw.minimap_circular = true;
    CHECK(ui_rt.add_widget(mw) == 1);

    ui_rt.set_minimap_state({10.0f, 0.0f, 5.0f}, 0.5f, {{{18.0f, 0.0f, 12.0f}, {1.0f, 0.2f, 0.2f, 1.0f}, 4.0f, false}});

    REQUIRE(ui_rt.save_manifest(manifest_path.string()));
    std::ifstream mf(manifest_path, std::ios::binary);
    REQUIRE(mf.good());
    const std::string saved((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    CHECK(saved.find("\"kind\": \"grid\"") != std::string::npos);
    CHECK(saved.find("\"cols\": 4") != std::string::npos);
    CHECK(saved.find("\"drag_swap\": true") != std::string::npos);
    CHECK(saved.find("\"kind\": \"viewport\"") != std::string::npos);
    CHECK(saved.find("\"range_m\": 60") != std::string::npos);
    CHECK(saved.find("\"circular\": true") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}


TEST_CASE("WebUI Step 3: Arabic RTL shaping, Gamepad Spatial Focus & UI Motion/Juice") {
    // 1. Arabic detection & contextual Presentation Forms-B + Lam-Alef ligature + BiDi RTL order
    CHECK_FALSE(nova::renderer::UiOverlay::contains_arabic("NOVA Engine +250 XP"));
    CHECK(nova::renderer::UiOverlay::contains_arabic("مرحبا"));

    // Isolated Lam-Alef ligature "لا" -> single glyph 0xFEFB
    const auto la_cps = nova::renderer::UiOverlay::shape_arabic_rtl_codepoints("لا");
    REQUIRE(la_cps.size() == 1u);
    CHECK(la_cps[0] == 0xFEFBu);

    // "سلام" -> Seen(initial 0xFEB3) + Lam-Alef(final 0xFEFC) + Meem(isolated 0xFEE1) -> visual RTL [0xFEE1, 0xFEFC, 0xFEB3]
    const auto salam_cps = nova::renderer::UiOverlay::shape_arabic_rtl_codepoints("سلام");
    REQUIRE(salam_cps.size() == 3u);
    CHECK(salam_cps[0] == 0xFEE1u);
    CHECK(salam_cps[1] == 0xFEFCu);
    CHECK(salam_cps[2] == 0xFEB3u);

    // Mixed Arabic + embedded LTR number/English run preserves "250" in left-to-right order
    const std::string mixed_utf8 = nova::renderer::UiOverlay::shape_arabic_rtl_utf8("تم +250 XP");
    CHECK(mixed_utf8.find("250") != std::string::npos);
    CHECK(mixed_utf8.find("XP") != std::string::npos);

    // 2. 2D Spatial Focus Navigation (Gamepad D-Pad / Left Stick) across a 2x2 widget grid
    nova::renderer::WebUiRuntime ui_rt;
    auto make_btn = [](const char* id, f32 x, f32 y, nova::renderer::WebUiRuntime::EnterAnim anim) {
        nova::renderer::WebUiRuntime::Widget w{};
        w.id = id;
        w.panel = "main";
        w.kind = nova::renderer::WebUiRuntime::WidgetKind::Button;
        w.x = x; w.y = y; w.w = 240.0f; w.h = 64.0f;
        w.enter_anim = anim;
        return w;
    };
    const int i_tl = ui_rt.add_widget(make_btn("btn_tl", 200.0f, 200.0f, nova::renderer::WebUiRuntime::EnterAnim::SlideUp));
    const int i_tr = ui_rt.add_widget(make_btn("btn_tr", 600.0f, 200.0f, nova::renderer::WebUiRuntime::EnterAnim::Pop));
    const int i_bl = ui_rt.add_widget(make_btn("btn_bl", 200.0f, 400.0f, nova::renderer::WebUiRuntime::EnterAnim::SlideLeft));
    const int i_br = ui_rt.add_widget(make_btn("btn_br", 600.0f, 400.0f, nova::renderer::WebUiRuntime::EnterAnim::Fade));
    const std::vector<int> cands{i_tl, i_tr, i_bl, i_br};

    CHECK(ui_rt.find_spatial_focus_neighbor(i_tl, +1.0f, 0.0f, cands, 1920u, 1080u) == i_tr);
    CHECK(ui_rt.find_spatial_focus_neighbor(i_tl, 0.0f, +1.0f, cands, 1920u, 1080u) == i_bl);
    CHECK(ui_rt.find_spatial_focus_neighbor(i_tr, -1.0f, 0.0f, cands, 1920u, 1080u) == i_tl);
    CHECK(ui_rt.find_spatial_focus_neighbor(i_tr, 0.0f, +1.0f, cands, 1920u, 1080u) == i_br);
    CHECK(ui_rt.find_spatial_focus_neighbor(i_br, 0.0f, -1.0f, cands, 1920u, 1080u) == i_tr);
    CHECK(ui_rt.find_spatial_focus_neighbor(i_br, -1.0f, 0.0f, cands, 1920u, 1080u) == i_bl);
    // Edge wraparound: Right from TR wraps to left edge (TL or BL)
    const int wrapped = ui_rt.find_spatial_focus_neighbor(i_tr, +1.0f, 0.0f, cands, 1920u, 1080u);
    CHECK((wrapped == i_tl || wrapped == i_bl));

    // 3. UI Motion & Juice triggers + Undo/Redo stack + EnterAnim manifest persistence
    CHECK(ui_rt.can_undo_layout());
    CHECK_FALSE(ui_rt.can_redo_layout());
    const usize before_undo_cnt = ui_rt.widget_count();
    REQUIRE(ui_rt.undo_layout_edit());
    CHECK(ui_rt.widget_count() == before_undo_cnt - 1u);
    CHECK(ui_rt.can_redo_layout());
    CHECK(ui_rt.layout_redo_count() == 1u);
    REQUIRE(ui_rt.redo_layout_edit());
    CHECK(ui_rt.widget_count() == before_undo_cnt);
    CHECK_FALSE(ui_rt.can_redo_layout());

    ui_rt.trigger_pulse("btn_tl", 1.2f);
    ui_rt.trigger_shake("btn_tr", 0.9f);
    ui_rt.trigger_damage_flash(0.85f);
    CHECK(ui_rt.widgets()[static_cast<usize>(i_tl)].pulse_t == doctest::Approx(1.2f));
    CHECK(ui_rt.widgets()[static_cast<usize>(i_tr)].shake_t == doctest::Approx(0.9f));

    const auto dir = make_temp_dir("nova_webui_step3");
    const auto manifest_path = dir / "juice_menu.nui.json";
    REQUIRE(ui_rt.save_manifest(manifest_path.string()));
    std::ifstream mf(manifest_path, std::ios::binary);
    REQUIRE(mf.good());
    const std::string saved((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    CHECK(saved.find("\"anim\": \"slide_up\"") != std::string::npos);
    CHECK(saved.find("\"anim\": \"pop\"") != std::string::npos);
    CHECK(saved.find("\"anim\": \"slide_left\"") != std::string::npos);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}
