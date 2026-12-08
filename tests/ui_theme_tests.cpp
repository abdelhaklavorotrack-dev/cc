#include "nova/gameplay/pawn_blueprint.hpp"
#include "nova/renderer/ui_overlay.hpp"
#include "nova/renderer/web_ui.hpp"
#include "nova/scripting/script_engine.hpp"
#include "ui_sdf_icons.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace {
float linear(float x) { return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f); }
float luminance(const nova::math::Vec4& c) {
    return 0.2126f * linear(c.x) + 0.7152f * linear(c.y) + 0.0722f * linear(c.z);
}
float contrast(const nova::math::Vec4& a, const nova::math::Vec4& b) {
    const float l1 = luminance(a), l2 = luminance(b);
    return (std::max(l1, l2) + 0.05f) / (std::min(l1, l2) + 0.05f);
}
} // namespace

TEST_CASE("NOVA Studio theme: readable text on common surfaces") {
    const auto& t = nova::renderer::kNovaStudioTheme;
    for (const auto& surface : {t.chrome, t.panel, t.panel_header, t.well, t.card, t.card_hover, t.selected}) {
        CHECK(contrast(t.text, surface) >= 4.5f);
        CHECK(contrast(t.muted_text, surface) >= 4.5f);
        CHECK(contrast(t.accent_text, surface) >= 4.5f);
        CHECK(contrast(t.positive_text, surface) >= 4.5f);
    }
    for (const auto& fill : {t.accent, t.accent_pressed, t.positive, t.danger}) {
        CHECK(contrast(t.on_accent, fill) >= 4.5f);
        CHECK(contrast(t.on_accent, nova::renderer::ui_shade(fill, -0.10f)) >= 4.5f);
    }
    for (const auto& indicator : {t.accent, t.positive, t.warning, t.danger}) {
        CHECK(contrast(indicator, t.panel) >= 3.0f);
    }
}

TEST_CASE("NOVA Studio theme: surface hierarchy and usable metrics") {
    const auto& t = nova::renderer::kNovaStudioTheme;
    CHECK(luminance(t.chrome) < luminance(t.panel));
    CHECK(luminance(t.panel) < luminance(t.card));
    CHECK(luminance(t.card) < luminance(t.card_hover));
    CHECK(t.control_h >= 28.0f);
    CHECK(t.font_caption > 0.0f);
    CHECK(t.font_caption <= t.font_label);
    CHECK(t.font_label <= t.font_body);
    CHECK(t.font_body <= t.font_title);
}

TEST_CASE("NOVA Studio controls: measured labels and icon centres align") {
    using nova::renderer::ui_centered_axis;
    for (const float scale : {0.75f, 1.0f, 1.25f, 2.0f}) {
        const float start = 17.0f * scale;
        const float width = 120.0f * scale;
        const float label = 54.0f * scale;
        CHECK(ui_centered_axis(start, width, label) + label * 0.5f == doctest::Approx(start + width * 0.5f));
        CHECK(ui_centered_axis(start, width, 0.0f) == doctest::Approx(start + width * 0.5f));
    }
}

TEST_CASE("NOVA icons: every icon is centred in its atlas cell and stays inside it") {
    using nova::renderer::detail::SdfIconAtlas;
    const auto atlas = nova::renderer::detail::bake_sdf_icon_atlas();
    REQUIRE(atlas.image.width == SdfIconAtlas::kCols * SdfIconAtlas::kCellPx);
    const unsigned cell = SdfIconAtlas::kCellPx;
    for (unsigned i = 0; i < SdfIconAtlas::kIconCount; ++i) {
        INFO("icon " << i);
        const unsigned ox = (i % SdfIconAtlas::kCols) * cell, oy = (i / SdfIconAtlas::kCols) * cell;
        int x0 = 1 << 20, y0 = 1 << 20, x1 = -1, y1 = -1;
        for (unsigned y = 0; y < cell; ++y)
            for (unsigned x = 0; x < cell; ++x) {
                const auto a = atlas.image.rgba[((oy + y) * atlas.image.width + ox + x) * 4u + 3u];
                if (a > 127) {
                    x0 = std::min<int>(x0, static_cast<int>(x)); x1 = std::max<int>(x1, static_cast<int>(x));
                    y0 = std::min<int>(y0, static_cast<int>(y)); y1 = std::max<int>(y1, static_cast<int>(y));
                }
            }
        REQUIRE(x1 >= 0);                       // has ink
        CHECK(x0 >= 2); CHECK(y0 >= 2);         // not clipped by the cell
        CHECK(x1 <= static_cast<int>(cell) - 3); CHECK(y1 <= static_cast<int>(cell) - 3);
        const float dx = static_cast<float>(x0 + x1 + 1) * 0.5f - cell * 0.5f, dy = static_cast<float>(y0 + y1 + 1) * 0.5f - cell * 0.5f;
        CHECK(std::abs(dy) <= 0.6f);
        CHECK(std::abs(dx) <= (i == static_cast<unsigned>(nova::renderer::UiIcon::Play) ? 2.0f : 0.6f));
    }
}

TEST_CASE("NOVA WebUI Phase 1: dynamic image bindings, world notifications, and 3D world marker projection") {
    using namespace nova::renderer;
    using namespace nova::math;

    // 1. Dynamic PNG/JPG image bindings + resolver fallback
    WebUiBindings bindings;
    std::string cur_icon = "assets/ui/nova_icon.png";
    bindings.bind_image("bp.WeaponIcon", [&] { return cur_icon; });
    bindings.image_resolver = [](std::string_view id, std::string& out) {
        if (id == "bp.Portrait") { out = "assets/ui/portrait.jpg"; return true; }
        return false;
    };
    CHECK(bindings.eval_image("bp.WeaponIcon") == "assets/ui/nova_icon.png");
    CHECK(bindings.eval_image("bp.Portrait") == "assets/ui/portrait.jpg");
    CHECK(bindings.eval_image("bp.Unknown").empty());

    // 2. World Notifications queue + per-channel clear
    WebUiRuntime ui_rt;
    ui_rt.push_notification("Sector Alpha Discovered", "New fast-travel unlocked", "toast", 4.0f, "assets/ui/nova_icon.png");
    ui_rt.push_notification("Player eliminated Bot_01", "", "killfeed", 3.0f);
    CHECK(ui_rt.active_notification_count() == 2u);
    ui_rt.clear_notifications("killfeed");
    CHECK(ui_rt.active_notification_count() == 1u);
    ui_rt.clear_notifications();
    CHECK(ui_rt.active_notification_count() == 0u);

    // 3. 3D World-Space Marker submission + camera projection (in-front, behind culling, edge clamp)
    const Mat4 view = look_at(Vec3{0.0f, 2.0f, 6.0f}, Vec3{0.0f, 2.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f});
    const Mat4 proj = perspective(radians(60.0f), 1920.0f / 1080.0f, 0.1f, 200.0f);
    ui_rt.set_world_camera(proj * view, Vec3{0.0f, 2.0f, 6.0f});

    Vec2 sp{};
    // Directly in front of camera -> projects right onto screen center (960, 540)
    REQUIRE(ui_rt.project_world_point(Vec3{0.0f, 2.0f, 0.0f}, 0.0f, 0.0f, 1920.0f, 1080.0f, sp, false));
    CHECK(sp.x == doctest::Approx(960.0f).epsilon(1.0f));
    CHECK(sp.y == doctest::Approx(540.0f).epsilon(1.0f));

    // Directly behind camera -> culled when clamp_to_edge == false, clamped when true
    CHECK_FALSE(ui_rt.project_world_point(Vec3{0.0f, 2.0f, 12.0f}, 0.0f, 0.0f, 1920.0f, 1080.0f, sp, false));
    REQUIRE(ui_rt.project_world_point(Vec3{0.0f, 2.0f, 12.0f}, 0.0f, 0.0f, 1920.0f, 1080.0f, sp, true));
    CHECK(sp.x >= 0.0f);
    CHECK(sp.x <= 1920.0f);

    // Deduplicated world marker submit by id
    WebUiRuntime::WorldMarkerInstance mk{};
    mk.id = "door_01";
    mk.template_name = "interact";
    mk.world_pos = {0.0f, 2.0f, 0.0f};
    mk.title = "[E] Open Hangar";
    ui_rt.submit_world_marker(mk);
    mk.title = "[E] Close Hangar";
    ui_rt.submit_world_marker(mk);
    CHECK(ui_rt.active_world_marker_count() == 1u);
    ui_rt.clear_world_markers();
    CHECK(ui_rt.active_world_marker_count() == 0u);
}

TEST_CASE("NOVA WebUI Phase 3: Blueprint UI nodes and Lua nova.ui_* scripting bridge") {
    using namespace nova;
    using namespace nova::gameplay;
    using namespace nova::scripting;

    // 1. Blueprint UI nodes execute & emit typed PawnActionEvents
    PawnBlueprintGraph bp;
    bp.clear();
    const u32 n_start = bp.add_node(BpNodeKind::EventOnPlayStart, {0.0f, 0.0f});
    const u32 n_not   = bp.add_node(BpNodeKind::UiNotify, {200.0f, 0.0f});
    const u32 n_img   = bp.add_node(BpNodeKind::UiSetImage, {400.0f, 0.0f});
    const u32 n_mrk   = bp.add_node(BpNodeKind::UiWorldMarker, {600.0f, 0.0f});
    CHECK(blueprint_node_category(BpNodeKind::UiNotify) == BpNodeCategory::Ui);
    CHECK(blueprint_node_category(BpNodeKind::UiSetImage) == BpNodeCategory::Ui);
    CHECK(blueprint_node_category(BpNodeKind::UiWorldMarker) == BpNodeCategory::Ui);
    bp.find_node(n_not)->param_str = "BOSS ALERT | Mech Inbound | toast";
    bp.find_node(n_not)->param_float = 4.5f;
    bp.find_node(n_img)->param_str = "bp.WeaponIcon=assets/ui/nova_icon.png";
    bp.find_node(n_mrk)->param_str = "enemy_hp | MECH-01";
    bp.find_node(n_mrk)->param_float = 0.75f;
    REQUIRE(bp.connect(n_start, 0, n_not, 0));
    REQUIRE(bp.connect(n_not, 0, n_img, 0));
    REQUIRE(bp.connect(n_img, 0, n_mrk, 0));

    PawnRuntimeState st{};
    st.feet_pos = {1.0f, 0.0f, -5.0f};
    std::vector<PawnActionEvent> actions;
    BpExecContext ctx{};
    ctx.state = &st;
    ctx.action_events = &actions;
    bp.trigger_event(BpNodeKind::EventOnPlayStart, ctx);

    REQUIRE(actions.size() == 3u);
    CHECK(actions[0].kind == PawnActionEvent::Kind::UiNotify);
    CHECK(actions[0].message == "BOSS ALERT | Mech Inbound | toast");
    CHECK(actions[0].scalar == doctest::Approx(4.5f));
    CHECK(actions[1].kind == PawnActionEvent::Kind::UiSetImage);
    CHECK(actions[1].message == "bp.WeaponIcon=assets/ui/nova_icon.png");
    CHECK(actions[2].kind == PawnActionEvent::Kind::UiWorldMarker);
    CHECK(actions[2].message == "enemy_hp | MECH-01");
    CHECK(actions[2].scalar == doctest::Approx(0.75f));

    // 2. Lua 5.4 nova.ui_* callbacks bridge cleanly
    ScriptEngine se;
    std::string got_notif, got_panel, got_img, got_marker;
    bool got_clear = false;
    ScriptHostCallbacks cb{};
    cb.ui_notify = [&](std::string_view t, std::string_view sub, std::string_view ch, nova::f32, std::string_view) {
        got_notif = std::string(t) + "|" + std::string(sub) + "|" + std::string(ch);
    };
    cb.ui_panel = [&](std::string_view p, bool show) {
        got_panel = std::string(p) + (show ? ":1" : ":0");
    };
    cb.ui_set_image = [&](std::string_view s, std::string_view p) {
        got_img = std::string(s) + "=" + std::string(p);
    };
    cb.ui_world_marker = [&](std::string_view id, std::string_view tpl, const nova::math::Vec3&, std::string_view title, nova::f32, bool) {
        got_marker = std::string(id) + "|" + std::string(tpl) + "|" + std::string(title);
    };
    cb.ui_clear_markers = [&]() { got_clear = true; };
    se.set_callbacks(std::move(cb));

    const auto tmp_lua = std::filesystem::temp_directory_path() / "nova_ui_phase3_test.lua";
    {
        std::ofstream f(tmp_lua, std::ios::binary | std::ios::trunc);
        f << "function on_start(self)\n"
          << "  nova.ui_notify('AREA CLEARED', '+100 XP', 'toast', 3.0)\n"
          << "  nova.ui_show_panel('mission_complete')\n"
          << "  nova.ui_set_image('bp.WeaponIcon', 'assets/ui/nova_icon.png')\n"
          << "  nova.ui_world_marker('m1', 'interact', 1, 2, 3, '[E] Loot', 0.5, true)\n"
          << "  nova.ui_clear_markers()\n"
          << "end\n";
    }
    ScriptEntityState ent{};
    ent.entity_uid = 999001u;
    ent.name = "UiTestActor";
    ScriptInputState inp{};
    REQUIRE(se.tick_entity(ent, tmp_lua, {0, 1, 0}, inp, 0.016f, 0.016f, false));
    std::error_code ec;
    std::filesystem::remove(tmp_lua, ec);

    CHECK(got_notif == "AREA CLEARED|+100 XP|toast");
    CHECK(got_panel == "mission_complete:1");
    CHECK(got_img == "bp.WeaponIcon=assets/ui/nova_icon.png");
    CHECK(got_marker == "m1|interact|[E] Loot");
    CHECK(got_clear);
}
