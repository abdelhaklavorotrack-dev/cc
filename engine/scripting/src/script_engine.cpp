#include "nova/scripting/script_engine.hpp"

#include "nova/core/fs_atomic.hpp"
#include "nova/core/log.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <format>
#include <fstream>
#include <sstream>

namespace nova::scripting {

namespace {

ScriptEngine* get_engine(lua_State* L) noexcept {
    return static_cast<ScriptEngine*>(lua_touserdata(L, lua_upvalueindex(1)));
}

void push_vec3_table(lua_State* L, const math::Vec3& v) {
    lua_createtable(L, 0, 3);
    lua_pushnumber(L, v.x); lua_setfield(L, -2, "x");
    lua_pushnumber(L, v.y); lua_setfield(L, -2, "y");
    lua_pushnumber(L, v.z); lua_setfield(L, -2, "z");
}

void read_vec3_field(lua_State* L, int table_idx, const char* key, math::Vec3& out) {
    lua_getfield(L, table_idx, key);
    if (lua_istable(L, -1)) {
        lua_getfield(L, -1, "x"); if (lua_isnumber(L, -1)) out.x = static_cast<f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
        lua_getfield(L, -1, "y"); if (lua_isnumber(L, -1)) out.y = static_cast<f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
        lua_getfield(L, -1, "z"); if (lua_isnumber(L, -1)) out.z = static_cast<f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

void push_entity_info_table(lua_State* L, const ScriptEntityInfo& info) {
    lua_createtable(L, 0, 10);
    lua_pushinteger(L, static_cast<lua_Integer>(info.entity_uid)); lua_setfield(L, -2, "id");
    lua_pushlstring(L, info.name.data(), info.name.size());        lua_setfield(L, -2, "name");
    lua_pushlstring(L, info.tag.data(), info.tag.size());          lua_setfield(L, -2, "tag");
    lua_pushnumber(L, info.position.x);                            lua_setfield(L, -2, "x");
    lua_pushnumber(L, info.position.y);                            lua_setfield(L, -2, "y");
    lua_pushnumber(L, info.position.z);                            lua_setfield(L, -2, "z");
    push_vec3_table(L, info.position);                             lua_setfield(L, -2, "position");
    lua_pushboolean(L, info.visible ? 1 : 0);                      lua_setfield(L, -2, "visible");
    lua_pushnumber(L, info.health);                                lua_setfield(L, -2, "health");
    lua_pushnumber(L, info.max_health);                            lua_setfield(L, -2, "max_health");
}

void read_target_arg(lua_State* L, int idx, u64& out_uid, std::string_view& out_name) {
    out_uid = 0;
    out_name = {};
    if (lua_isinteger(L, idx)) {
        const lua_Integer iv = lua_tointeger(L, idx);
        if (iv > 0) out_uid = static_cast<u64>(iv);
    } else if (lua_isnumber(L, idx)) {
        const f64 nv = lua_tonumber(L, idx);
        if (nv > 0.0) out_uid = static_cast<u64>(nv);
    } else if (lua_isstring(L, idx)) {
        size_t len = 0;
        const char* s = lua_tolstring(L, idx, &len);
        if (s && len > 0) out_name = std::string_view(s, len);
    }
}

void push_script_var(lua_State* L, const ScriptVar& v) {
    if (const auto* d = std::get_if<f64>(&v)) {
        lua_pushnumber(L, *d);
    } else if (const auto* b = std::get_if<bool>(&v)) {
        lua_pushboolean(L, *b ? 1 : 0);
    } else if (const auto* s = std::get_if<std::string>(&v)) {
        lua_pushlstring(L, s->data(), s->size());
    } else {
        lua_pushnil(L);
    }
}

std::string sanitize_slot_name(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(c);
        }
    }
    if (out.empty()) out = "slot1";
    if (out.size() > 48u) out.resize(48u);
    return out;
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8u);
    for (char c : s) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"':  out += "\\\""; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (static_cast<unsigned char>(c) >= 0x20u) out.push_back(c);
            break;
        }
    }
    return out;
}

std::string json_unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (usize i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1u < s.size()) {
            ++i;
            switch (s[i]) {
            case 'n':  out.push_back('\n'); break;
            case 'r':  out.push_back('\r'); break;
            case 't':  out.push_back('\t'); break;
            case '"':  out.push_back('"');  break;
            case '\\': out.push_back('\\'); break;
            default:   out.push_back(s[i]); break;
            }
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

// ---- Core Utility & Audio Bindings ----

int lua_nova_log(lua_State* L) {
    const char* msg = luaL_optstring(L, 1, "");
    if (auto* eng = get_engine(L); eng && eng->callbacks().on_log) {
        eng->callbacks().on_log(msg);
    } else {
        NOVA_INFO("Lua", "{}", msg);
    }
    return 0;
}

int lua_nova_toast(lua_State* L) {
    const char* msg = luaL_optstring(L, 1, "");
    if (auto* eng = get_engine(L); eng && eng->callbacks().on_toast) {
        eng->callbacks().on_toast(msg);
    }
    return 0;
}

int lua_nova_play_sound(lua_State* L) {
    const f32 x = static_cast<f32>(luaL_optnumber(L, 1, 0.0));
    const f32 y = static_cast<f32>(luaL_optnumber(L, 2, 0.0));
    const f32 z = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
    const f32 pitch = static_cast<f32>(luaL_optnumber(L, 4, 1.0));
    if (auto* eng = get_engine(L); eng && eng->callbacks().on_play_sound) {
        eng->callbacks().on_play_sound({x, y, z}, pitch);
    }
    return 0;
}

int lua_nova_dist(lua_State* L) {
    const f64 dx = luaL_checknumber(L, 1) - luaL_checknumber(L, 4);
    const f64 dy = luaL_checknumber(L, 2) - luaL_checknumber(L, 5);
    const f64 dz = luaL_checknumber(L, 3) - luaL_checknumber(L, 6);
    lua_pushnumber(L, std::sqrt(dx * dx + dy * dy + dz * dz));
    return 1;
}

int lua_nova_lerp(lua_State* L) {
    const f64 a = luaL_checknumber(L, 1);
    const f64 b = luaL_checknumber(L, 2);
    const f64 t = luaL_checknumber(L, 3);
    lua_pushnumber(L, a + (b - a) * t);
    return 1;
}

int lua_nova_clamp(lua_State* L) {
    const f64 v = luaL_checknumber(L, 1);
    const f64 lo = luaL_checknumber(L, 2);
    const f64 hi = luaL_checknumber(L, 3);
    lua_pushnumber(L, std::clamp(v, lo, hi));
    return 1;
}

// ---- Input Bindings ----

int lua_nova_is_key_down(lua_State* L) {
    const char* key = luaL_optstring(L, 1, "");
    bool down = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().is_key_down) {
        down = eng->callbacks().is_key_down(key);
    }
    lua_pushboolean(L, down ? 1 : 0);
    return 1;
}

int lua_nova_was_key_pressed(lua_State* L) {
    const char* key = luaL_optstring(L, 1, "");
    bool pressed = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().was_key_pressed) {
        pressed = eng->callbacks().was_key_pressed(key);
    }
    lua_pushboolean(L, pressed ? 1 : 0);
    return 1;
}

// ---- Physics & Combat Bindings ----

int lua_nova_raycast(lua_State* L) {
    const f32 ox = static_cast<f32>(luaL_checknumber(L, 1));
    const f32 oy = static_cast<f32>(luaL_checknumber(L, 2));
    const f32 oz = static_cast<f32>(luaL_checknumber(L, 3));
    const f32 dx = static_cast<f32>(luaL_checknumber(L, 4));
    const f32 dy = static_cast<f32>(luaL_checknumber(L, 5));
    const f32 dz = static_cast<f32>(luaL_checknumber(L, 6));
    const f32 max_dist = static_cast<f32>(luaL_optnumber(L, 7, 100.0));
    const bool ignore_self = lua_isnoneornil(L, 8) ? true : (lua_toboolean(L, 8) != 0);

    auto* eng = get_engine(L);
    if (!eng || !eng->callbacks().raycast) {
        lua_pushnil(L);
        return 1;
    }
    const u64 ignore_uid = ignore_self ? eng->current_entity_uid() : 0u;
    const ScriptRaycastHit h = eng->callbacks().raycast({ox, oy, oz}, {dx, dy, dz}, max_dist, ignore_uid);
    if (!h.hit) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 10);
    lua_pushboolean(L, 1);                                            lua_setfield(L, -2, "hit");
    lua_pushnumber(L, h.distance);                                    lua_setfield(L, -2, "distance");
    lua_pushinteger(L, static_cast<lua_Integer>(h.entity_uid));       lua_setfield(L, -2, "entity_id");
    lua_pushlstring(L, h.entity_name.data(), h.entity_name.size());   lua_setfield(L, -2, "entity_name");
    lua_pushnumber(L, h.point.x);                                     lua_setfield(L, -2, "x");
    lua_pushnumber(L, h.point.y);                                     lua_setfield(L, -2, "y");
    lua_pushnumber(L, h.point.z);                                     lua_setfield(L, -2, "z");
    lua_pushnumber(L, h.normal.x);                                    lua_setfield(L, -2, "nx");
    lua_pushnumber(L, h.normal.y);                                    lua_setfield(L, -2, "ny");
    lua_pushnumber(L, h.normal.z);                                    lua_setfield(L, -2, "nz");
    return 1;
}

int lua_nova_add_impulse(lua_State* L) {
    u64 uid = 0;
    std::string_view name;
    read_target_arg(L, 1, uid, name);
    const f32 ix = static_cast<f32>(luaL_checknumber(L, 2));
    const f32 iy = static_cast<f32>(luaL_checknumber(L, 3));
    const f32 iz = static_cast<f32>(luaL_checknumber(L, 4));
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().add_impulse) {
        ok = eng->callbacks().add_impulse(uid, name, {ix, iy, iz});
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int lua_nova_damage_entity(lua_State* L) {
    u64 uid = 0;
    std::string_view name;
    read_target_arg(L, 1, uid, name);
    const f32 dmg = static_cast<f32>(luaL_checknumber(L, 2));
    const f32 hx = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
    const f32 hy = static_cast<f32>(luaL_optnumber(L, 4, 0.0));
    const f32 hz = static_cast<f32>(luaL_optnumber(L, 5, 0.0));
    const f32 dx = static_cast<f32>(luaL_optnumber(L, 6, 0.0));
    const f32 dy = static_cast<f32>(luaL_optnumber(L, 7, 1.0));
    const f32 dz = static_cast<f32>(luaL_optnumber(L, 8, 0.0));
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().damage_entity) {
        ok = eng->callbacks().damage_entity(uid, name, dmg, {hx, hy, hz}, {dx, dy, dz});
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

// ---- World, Entity & Prefab Bindings ----

int lua_nova_find_entity(lua_State* L) {
    u64 uid = 0;
    std::string_view name;
    read_target_arg(L, 1, uid, name);
    auto* eng = get_engine(L);
    if (!eng || !eng->callbacks().find_entity) {
        lua_pushnil(L);
        return 1;
    }
    const auto info = eng->callbacks().find_entity(uid, name);
    if (!info) {
        lua_pushnil(L);
        return 1;
    }
    push_entity_info_table(L, *info);
    return 1;
}

int lua_nova_find_entities_by_tag(lua_State* L) {
    const char* tag = luaL_optstring(L, 1, "");
    lua_newtable(L);
    auto* eng = get_engine(L);
    if (!eng || !eng->callbacks().find_entities_by_tag || !*tag) {
        return 1;
    }
    const auto list = eng->callbacks().find_entities_by_tag(tag);
    for (usize i = 0; i < list.size(); ++i) {
        push_entity_info_table(L, list[i]);
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1u));
    }
    return 1;
}

int lua_nova_set_entity_pos(lua_State* L) {
    u64 uid = 0;
    std::string_view name;
    read_target_arg(L, 1, uid, name);
    const f32 x = static_cast<f32>(luaL_checknumber(L, 2));
    const f32 y = static_cast<f32>(luaL_checknumber(L, 3));
    const f32 z = static_cast<f32>(luaL_checknumber(L, 4));
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().set_entity_pos) {
        ok = eng->callbacks().set_entity_pos(uid, name, {x, y, z});
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int lua_nova_set_entity_visible(lua_State* L) {
    u64 uid = 0;
    std::string_view name;
    read_target_arg(L, 1, uid, name);
    const bool vis = lua_toboolean(L, 2) != 0;
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().set_entity_visible) {
        ok = eng->callbacks().set_entity_visible(uid, name, vis);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int lua_nova_spawn_prefab(lua_State* L) {
    const char* prefab = luaL_checkstring(L, 1);
    const f32 x = static_cast<f32>(luaL_optnumber(L, 2, 0.0));
    const f32 y = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
    const f32 z = static_cast<f32>(luaL_optnumber(L, 4, 0.0));
    const f32 yaw = static_cast<f32>(luaL_optnumber(L, 5, 0.0));
    u64 new_uid = 0;
    if (auto* eng = get_engine(L); eng && eng->callbacks().spawn_prefab) {
        new_uid = eng->callbacks().spawn_prefab(prefab, {x, y, z}, yaw);
    }
    if (new_uid == 0u) {
        lua_pushnil(L);
    } else {
        lua_pushinteger(L, static_cast<lua_Integer>(new_uid));
    }
    return 1;
}

int lua_nova_destroy_entity(lua_State* L) {
    u64 uid = 0;
    std::string_view name;
    if (lua_isnoneornil(L, 1)) {
        if (auto* eng = get_engine(L)) uid = eng->current_entity_uid();
    } else {
        read_target_arg(L, 1, uid, name);
    }
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().destroy_entity) {
        ok = eng->callbacks().destroy_entity(uid, name);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int lua_nova_send_event(lua_State* L) {
    u64 uid = 0;
    std::string_view name;
    read_target_arg(L, 1, uid, name);
    const char* ev = luaL_checkstring(L, 2);
    std::string_view arg_str{};
    f32 arg_num = 0.0f;
    if (lua_isnumber(L, 3)) {
        arg_num = static_cast<f32>(lua_tonumber(L, 3));
    } else if (lua_isstring(L, 3)) {
        size_t len = 0;
        const char* s = lua_tolstring(L, 3, &len);
        if (s && len > 0) arg_str = std::string_view(s, len);
    }
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().send_event) {
        ok = eng->callbacks().send_event(uid, name, ev, arg_str, arg_num);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

// ---- Actor Graph bridge: nova.signal(actor, tag [, value]) / nova.broadcast(tag [, value]) ----

int lua_nova_signal(lua_State* L) {
    u64 uid = 0;
    std::string_view name;
    read_target_arg(L, 1, uid, name);
    const char* tag = luaL_checkstring(L, 2);
    const f32 value = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
    bool ok = false;
    if (uid != 0 || !name.empty()) {
        if (auto* eng = get_engine(L); eng && eng->callbacks().actor_signal) {
            ok = eng->callbacks().actor_signal(uid, name, tag, value);
        }
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int lua_nova_broadcast(lua_State* L) {
    const char* tag = luaL_checkstring(L, 1);
    const f32 value = static_cast<f32>(luaL_optnumber(L, 2, 0.0));
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().actor_signal) {
        ok = eng->callbacks().actor_signal(0, {}, tag, value);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

// ---- Player Stats & Movement Bindings ----

int lua_nova_get_player_health(lua_State* L) {
    f32 hp = 100.0f;
    f32 max_hp = 100.0f;
    if (auto* eng = get_engine(L); eng && eng->callbacks().get_player_state) {
        const auto ps = eng->callbacks().get_player_state();
        hp = ps.health;
        max_hp = ps.max_health;
    }
    lua_pushnumber(L, hp);
    lua_pushnumber(L, max_hp);
    return 2;
}

int lua_nova_set_player_health(lua_State* L) {
    const f32 hp = static_cast<f32>(luaL_checknumber(L, 1));
    if (auto* eng = get_engine(L); eng && eng->callbacks().set_player_health) {
        eng->callbacks().set_player_health(hp);
    }
    return 0;
}

int lua_nova_damage_player(lua_State* L) {
    const f32 dmg = static_cast<f32>(luaL_checknumber(L, 1));
    if (auto* eng = get_engine(L); eng && eng->callbacks().damage_player) {
        eng->callbacks().damage_player(dmg);
    }
    return 0;
}

int lua_nova_heal_player(lua_State* L) {
    const f32 amt = static_cast<f32>(luaL_checknumber(L, 1));
    if (auto* eng = get_engine(L); eng && eng->callbacks().damage_player) {
        eng->callbacks().damage_player(-std::abs(amt));
    }
    return 0;
}

int lua_nova_get_player_pos(lua_State* L) {
    math::Vec3 p{0.0f, 0.0f, 0.0f};
    if (auto* eng = get_engine(L); eng && eng->callbacks().get_player_state) {
        p = eng->callbacks().get_player_state().position;
    }
    lua_pushnumber(L, p.x);
    lua_pushnumber(L, p.y);
    lua_pushnumber(L, p.z);
    return 3;
}

int lua_nova_teleport_player(lua_State* L) {
    const f32 x = static_cast<f32>(luaL_checknumber(L, 1));
    const f32 y = static_cast<f32>(luaL_checknumber(L, 2));
    const f32 z = static_cast<f32>(luaL_checknumber(L, 3));
    if (auto* eng = get_engine(L); eng && eng->callbacks().teleport_player) {
        eng->callbacks().teleport_player({x, y, z});
    }
    return 0;
}

// ---- Global Variables, HUD Bridge, Scene Loading & Save/Load ----

int lua_nova_set_var(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    auto* eng = get_engine(L);
    if (!eng || !key || !*key) return 0;
    if (lua_isboolean(L, 2)) {
        eng->set_var(key, lua_toboolean(L, 2) != 0);
    } else if (lua_isnumber(L, 2)) {
        eng->set_var(key, static_cast<f64>(lua_tonumber(L, 2)));
    } else if (lua_isstring(L, 2)) {
        size_t len = 0;
        const char* s = lua_tolstring(L, 2, &len);
        eng->set_var(key, std::string(s ? s : "", len));
    }
    return 0;
}

int lua_nova_get_var(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    auto* eng = get_engine(L);
    if (eng && key && *key) {
        if (const auto v = eng->get_var(key)) {
            push_script_var(L, *v);
            return 1;
        }
    }
    if (lua_gettop(L) >= 2) {
        lua_pushvalue(L, 2);
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

int lua_nova_loc(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    if (!key) { lua_pushliteral(L, ""); return 1; }
    if (auto* eng = get_engine(L); eng && eng->callbacks().localize) {
        const std::string res = eng->callbacks().localize(key);
        lua_pushlstring(L, res.data(), res.size());
        return 1;
    }
    lua_pushstring(L, key);
    return 1;
}

int lua_nova_set_locale(lua_State* L) {
    const char* code = luaL_checkstring(L, 1);
    if (auto* eng = get_engine(L); eng && code && *code && eng->callbacks().set_locale) {
        eng->callbacks().set_locale(code);
    }
    return 0;
}

int lua_nova_get_locale(lua_State* L) {
    if (auto* eng = get_engine(L); eng && eng->callbacks().get_locale) {
        const std::string lc = eng->callbacks().get_locale();
        lua_pushlstring(L, lc.data(), lc.size());
        return 1;
    }
    lua_pushliteral(L, "en");
    return 1;
}

int lua_nova_load_scene(lua_State* L) {
    const char* scene = luaL_checkstring(L, 1);
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().load_scene) {
        ok = eng->callbacks().load_scene(scene);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

// nova.play_music("Music/theme.ogg" [, fade_s]) -> bool ; nova.play_music("") = the level's music
int lua_nova_play_music(lua_State* L) {
    const char* path = luaL_optstring(L, 1, "");
    const f32 fade = static_cast<f32>(luaL_optnumber(L, 2, -1.0));
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().play_music) ok = eng->callbacks().play_music(path, fade);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int lua_nova_stop_music(lua_State* L) {
    const f32 fade = static_cast<f32>(luaL_optnumber(L, 1, -1.0));
    if (auto* eng = get_engine(L); eng && eng->callbacks().stop_music) eng->callbacks().stop_music(fade);
    return 0;
}

// nova.set_volume("music", 0.5) -> bool
int lua_nova_set_volume(lua_State* L) {
    const char* bus = luaL_checkstring(L, 1);
    const f32 v = static_cast<f32>(luaL_checknumber(L, 2));
    bool ok = false;
    if (auto* eng = get_engine(L); eng && eng->callbacks().set_volume) ok = eng->callbacks().set_volume(bus, v);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

// nova.get_volume("music") -> number or nil
int lua_nova_get_volume(lua_State* L) {
    const char* bus = luaL_checkstring(L, 1);
    f32 v = 0.0f;
    if (auto* eng = get_engine(L); eng && eng->callbacks().get_volume && eng->callbacks().get_volume(bus, v)) {
        lua_pushnumber(L, static_cast<lua_Number>(v));
    } else {
        lua_pushnil(L);
    }
    return 1;
}

int lua_nova_save_game(lua_State* L) {
    const char* slot = luaL_optstring(L, 1, "slot1");
    bool ok = false;
    if (auto* eng = get_engine(L)) {
        ok = eng->save_game(slot);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int lua_nova_load_game(lua_State* L) {
    const char* slot = luaL_optstring(L, 1, "slot1");
    bool ok = false;
    if (auto* eng = get_engine(L)) {
        ok = eng->load_game(slot);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int lua_nova_find_path(lua_State* L) {
    const f32 sx = static_cast<f32>(luaL_checknumber(L, 1));
    const f32 sy = static_cast<f32>(luaL_checknumber(L, 2));
    const f32 sz = static_cast<f32>(luaL_checknumber(L, 3));
    const f32 gx = static_cast<f32>(luaL_checknumber(L, 4));
    const f32 gy = static_cast<f32>(luaL_checknumber(L, 5));
    const f32 gz = static_cast<f32>(luaL_checknumber(L, 6));
    lua_newtable(L);
    auto* eng = get_engine(L);
    if (!eng || !eng->callbacks().find_path) return 1;
    const auto pts = eng->callbacks().find_path({sx, sy, sz}, {gx, gy, gz});
    for (usize i = 0; i < pts.size(); ++i) {
        push_vec3_table(L, pts[i]);
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1u));
    }
    return 1;
}

int lua_nova_ui_notify(lua_State* L) {
    const char* title = luaL_checkstring(L, 1);
    const char* sub   = luaL_optstring(L, 2, "");
    const char* ch    = luaL_optstring(L, 3, "toast");
    const f32 dur     = static_cast<f32>(luaL_optnumber(L, 4, 3.8));
    const char* icon  = luaL_optstring(L, 5, "");
    if (auto* eng = get_engine(L); eng && eng->callbacks().ui_notify) {
        eng->callbacks().ui_notify(title, sub, ch, dur, icon);
    }
    return 0;
}

int lua_nova_ui_show_panel(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    if (auto* eng = get_engine(L); eng && eng->callbacks().ui_panel) {
        eng->callbacks().ui_panel(name, true);
    }
    return 0;
}

int lua_nova_ui_hide_panel(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    if (auto* eng = get_engine(L); eng && eng->callbacks().ui_panel) {
        eng->callbacks().ui_panel(name, false);
    }
    return 0;
}

int lua_nova_ui_set_image(lua_State* L) {
    const char* slot = luaL_checkstring(L, 1);
    const char* path = luaL_checkstring(L, 2);
    if (auto* eng = get_engine(L); eng && eng->callbacks().ui_set_image) {
        eng->callbacks().ui_set_image(slot, path);
    }
    return 0;
}

int lua_nova_ui_world_marker(lua_State* L) {
    const char* id    = luaL_checkstring(L, 1);
    const char* tpl   = luaL_checkstring(L, 2);
    const f32 x       = static_cast<f32>(luaL_checknumber(L, 3));
    const f32 y       = static_cast<f32>(luaL_checknumber(L, 4));
    const f32 z       = static_cast<f32>(luaL_checknumber(L, 5));
    const char* title = luaL_optstring(L, 6, "");
    const f32 prog    = static_cast<f32>(luaL_optnumber(L, 7, -1.0));
    const bool clamp  = (lua_gettop(L) >= 8 && lua_toboolean(L, 8) != 0);
    if (auto* eng = get_engine(L); eng && eng->callbacks().ui_world_marker) {
        eng->callbacks().ui_world_marker(id, tpl, {x, y, z}, title, prog, clamp);
    }
    return 0;
}

int lua_nova_ui_clear_markers(lua_State* L) {
    if (auto* eng = get_engine(L); eng && eng->callbacks().ui_clear_markers) {
        eng->callbacks().ui_clear_markers();
    }
    return 0;
}

int lua_nova_explode(lua_State* L) {
    if (auto* eng = get_engine(L); eng && eng->callbacks().trigger_explosion) {
        const f32 x = static_cast<f32>(luaL_optnumber(L, 1, 0.0));
        const f32 y = static_cast<f32>(luaL_optnumber(L, 2, 0.5));
        const f32 z = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
        const f32 tnt = static_cast<f32>(luaL_optnumber(L, 4, 12.0));
        const f32 rad = static_cast<f32>(luaL_optnumber(L, 5, -1.0));
        const int preset = static_cast<int>(luaL_optinteger(L, 6, -1));
        eng->callbacks().trigger_explosion({x, y, z}, tnt, rad, preset);
    }
    return 0;
}

int lua_nova_spawn_fire(lua_State* L) {
    if (auto* eng = get_engine(L); eng && eng->callbacks().spawn_fire) {
        const f32 x = static_cast<f32>(luaL_optnumber(L, 1, 0.0));
        const f32 y = static_cast<f32>(luaL_optnumber(L, 2, 0.0));
        const f32 z = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
        const f32 rad = static_cast<f32>(luaL_optnumber(L, 4, -1.0));
        const f32 h   = static_cast<f32>(luaL_optnumber(L, 5, -1.0));
        const int preset = static_cast<int>(luaL_optinteger(L, 6, -1));
        const f32 dur = static_cast<f32>(luaL_optnumber(L, 7, -1.0));
        eng->callbacks().spawn_fire({x, y, z}, rad, h, preset, dur);
    }
    return 0;
}

int lua_nova_extinguish_fire(lua_State* L) {
    if (auto* eng = get_engine(L); eng && eng->callbacks().extinguish_fire) {
        const f32 x = static_cast<f32>(luaL_optnumber(L, 1, 0.0));
        const f32 y = static_cast<f32>(luaL_optnumber(L, 2, 0.0));
        const f32 z = static_cast<f32>(luaL_optnumber(L, 3, 0.0));
        const f32 rad = static_cast<f32>(luaL_optnumber(L, 4, -1.0));
        eng->callbacks().extinguish_fire({x, y, z}, rad);
    }
    return 0;
}

} // namespace

ScriptEngine::ScriptEngine() { init_vm(); }
ScriptEngine::~ScriptEngine() { shutdown_vm(); }

void* ScriptEngine::budget_alloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) noexcept {
    auto* mem = static_cast<MemoryBudget*>(ud);
    // When ptr is null, Lua passes the object type tag in osize, not a size.
    const std::size_t old_size = ptr ? osize : 0u;
    if (nsize == 0u) {
        std::free(ptr);
        mem->used -= old_size;
        return nullptr;
    }
    // Only growth may fail; Lua requires shrinking reallocations to succeed.
    if (nsize > old_size && mem->limit != 0u && mem->used - old_size + nsize > mem->limit) {
        return nullptr;
    }
    void* p = std::realloc(ptr, nsize);
    if (!p) return nullptr;
    mem->used = mem->used - old_size + nsize;
    return p;
}

void ScriptEngine::set_callbacks(ScriptHostCallbacks cb) {
    callbacks_ = std::move(cb);
}

void ScriptEngine::set_var(const std::string& key, ScriptVar value) {
    vars_[key] = value;
    if (callbacks_.on_var_changed) {
        callbacks_.on_var_changed(key, vars_[key]);
    }
}

std::optional<ScriptVar> ScriptEngine::get_var(std::string_view key) const {
    auto it = vars_.find(std::string(key));
    if (it == vars_.end()) return std::nullopt;
    return it->second;
}

void ScriptEngine::clear_vars() {
    vars_.clear();
}

bool ScriptEngine::save_game(std::string_view slot_name) {
    std::filesystem::path dir;
    if (callbacks_.get_saves_dir) {
        dir = callbacks_.get_saves_dir();
    }
    if (dir.empty()) {
        dir = std::filesystem::path("Saves");
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string safe_slot = sanitize_slot_name(slot_name);
    const std::filesystem::path fp = dir / (safe_slot + ".nova.save.json");

    ScriptPlayerState ps{};
    const bool has_ps = static_cast<bool>(callbacks_.get_player_state);
    if (has_ps) ps = callbacks_.get_player_state();

    std::ostringstream ss;
    ss << "{\n";
    ss << "  \"nova_save_version\": 1,\n";
    if (has_ps) {
        ss << std::format("  \"player_health\": {:.3f},\n", ps.health);
        ss << std::format("  \"player_pos\": [{:.4f}, {:.4f}, {:.4f}],\n", ps.position.x, ps.position.y, ps.position.z);
    }
    ss << "  \"vars\": {\n";
    std::vector<std::string> keys;
    keys.reserve(vars_.size());
    for (const auto& [k, _] : vars_) keys.push_back(k);
    std::sort(keys.begin(), keys.end());
    for (usize i = 0; i < keys.size(); ++i) {
        const auto& k = keys[i];
        const auto& v = vars_.at(k);
        ss << "    \"" << json_escape(k) << "\": ";
        if (const auto* d = std::get_if<f64>(&v)) {
            ss << std::format("{:.6g}", *d);
        } else if (const auto* b = std::get_if<bool>(&v)) {
            ss << (*b ? "true" : "false");
        } else if (const auto* s = std::get_if<std::string>(&v)) {
            ss << "\"" << json_escape(*s) << "\"";
        }
        ss << ((i + 1u < keys.size()) ? ",\n" : "\n");
    }
    ss << "  }\n}\n";
    return core::write_file_atomic(fp, ss.str()).has_value();
}

bool ScriptEngine::load_game(std::string_view slot_name) {
    std::filesystem::path dir;
    if (callbacks_.get_saves_dir) {
        dir = callbacks_.get_saves_dir();
    }
    if (dir.empty()) {
        dir = std::filesystem::path("Saves");
    }
    const std::string safe_slot = sanitize_slot_name(slot_name);
    const std::filesystem::path fp = dir / (safe_slot + ".nova.save.json");
    std::ifstream f(fp, std::ios::binary);
    if (!f) return false;

    bool in_vars = false;
    std::string line;
    while (std::getline(f, line)) {
        auto trim = [](std::string_view sv) -> std::string_view {
            while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
            while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
            return sv;
        };
        std::string_view sv = trim(line);
        if (sv.empty()) continue;
        if (sv.find("\"vars\"") != std::string_view::npos && sv.find('{') != std::string_view::npos) {
            in_vars = true;
            continue;
        }
        if (in_vars && sv.front() == '}') {
            in_vars = false;
            continue;
        }
        if (!in_vars) {
            if (sv.starts_with("\"player_health\"")) {
                const usize colon = sv.find(':');
                if (colon != std::string_view::npos && callbacks_.set_player_health) {
                    const f32 hp = std::strtof(std::string(trim(sv.substr(colon + 1))).c_str(), nullptr);
                    callbacks_.set_player_health(hp);
                }
            } else if (sv.starts_with("\"player_pos\"")) {
                const usize lb = sv.find('[');
                const usize rb = sv.find(']');
                if (lb != std::string_view::npos && rb != std::string_view::npos && rb > lb && callbacks_.teleport_player) {
                    std::string nums(sv.substr(lb + 1, rb - lb - 1));
                    f32 px = 0.0f, py = 0.0f, pz = 0.0f;
                    char* p = nums.data();
                    px = std::strtof(p, &p);
                    if (*p == ',') ++p;
                    py = std::strtof(p, &p);
                    if (*p == ',') ++p;
                    pz = std::strtof(p, &p);
                    callbacks_.teleport_player({px, py, pz});
                }
            }
            continue;
        }
        // Parse `"key": value` inside vars block
        if (sv.front() != '"') continue;
        usize key_end = 1;
        while (key_end < sv.size()) {
            if (sv[key_end] == '\\') { key_end += 2; continue; }
            if (sv[key_end] == '"') break;
            ++key_end;
        }
        if (key_end >= sv.size()) continue;
        const std::string key = json_unescape(sv.substr(1, key_end - 1));
        const usize colon = sv.find(':', key_end + 1);
        if (colon == std::string_view::npos) continue;
        std::string_view val = trim(sv.substr(colon + 1));
        if (!val.empty() && val.back() == ',') val = trim(val.substr(0, val.size() - 1));
        if (val.empty()) continue;

        if (val == "true") {
            set_var(key, true);
        } else if (val == "false") {
            set_var(key, false);
        } else if (val.size() >= 2u && val.front() == '"' && val.back() == '"') {
            set_var(key, json_unescape(val.substr(1, val.size() - 2)));
        } else {
            char* endp = nullptr;
            const std::string vstr(val);
            const f64 num = std::strtod(vstr.c_str(), &endp);
            if (endp != vstr.c_str()) {
                set_var(key, num);
            }
        }
    }
    return true;
}

void ScriptEngine::init_vm() {
    shutdown_vm();
    mem_.used = 0u;
    L_ = lua_newstate(&ScriptEngine::budget_alloc, &mem_);
    if (!L_) return;
    lua_atpanic(L_, [](lua_State* L) -> int {
        const char* msg = lua_tostring(L, -1);
        NOVA_ERROR("lua", "Unprotected Lua error (panic): {}", msg ? msg : "?");
        return 0;
    });

    // Sandboxed standard libraries: safe math/string/table/utf8/base ONLY (NO os/io/package/debug!)
    luaL_requiref(L_, "_G", luaopen_base, 1); lua_pop(L_, 1);
    luaL_requiref(L_, LUA_MATHLIBNAME, luaopen_math, 1); lua_pop(L_, 1);
    luaL_requiref(L_, LUA_STRLIBNAME, luaopen_string, 1); lua_pop(L_, 1);
    luaL_requiref(L_, LUA_TABLIBNAME, luaopen_table, 1); lua_pop(L_, 1);
    luaL_requiref(L_, LUA_UTF8LIBNAME, luaopen_utf8, 1); lua_pop(L_, 1);

    // Strip unsafe filesystem loaders from base
    lua_pushnil(L_); lua_setglobal(L_, "dofile");
    lua_pushnil(L_); lua_setglobal(L_, "loadfile");
    // `load` accepts binary chunks ("b" mode) and Lua 5.4 has no bytecode verifier, so crafted bytecode
    // can corrupt the VM. `string.dump` is the matching producer. Scripts only ever need source loading,
    // which the engine does itself in text-only mode.
    lua_pushnil(L_); lua_setglobal(L_, "load");
    lua_getglobal(L_, LUA_STRLIBNAME);
    if (lua_istable(L_, -1)) {
        lua_pushnil(L_);
        lua_setfield(L_, -2, "dump");
    }
    lua_pop(L_, 1);

    // Register `nova` engine Gameplay API table
    lua_createtable(L_, 0, 32);
    auto reg_cb = [&](const char* name, lua_CFunction fn) {
        lua_pushlightuserdata(L_, this);
        lua_pushcclosure(L_, fn, 1);
        lua_setfield(L_, -2, name);
    };
    // Core & Math
    reg_cb("log",                lua_nova_log);
    reg_cb("toast",              lua_nova_toast);
    reg_cb("play_sound",         lua_nova_play_sound);
    lua_pushcfunction(L_, lua_nova_dist);  lua_setfield(L_, -2, "dist");
    lua_pushcfunction(L_, lua_nova_lerp);  lua_setfield(L_, -2, "lerp");
    lua_pushcfunction(L_, lua_nova_clamp); lua_setfield(L_, -2, "clamp");
    // Input
    reg_cb("is_key_down",        lua_nova_is_key_down);
    reg_cb("was_key_pressed",    lua_nova_was_key_pressed);
    // Physics & Combat
    reg_cb("raycast",            lua_nova_raycast);
    reg_cb("add_impulse",        lua_nova_add_impulse);
    reg_cb("damage_entity",      lua_nova_damage_entity);
    // World / Entities / Prefabs
    reg_cb("find_entity",        lua_nova_find_entity);
    reg_cb("find_entities_by_tag", lua_nova_find_entities_by_tag);
    reg_cb("set_entity_pos",     lua_nova_set_entity_pos);
    reg_cb("set_entity_visible", lua_nova_set_entity_visible);
    reg_cb("spawn_prefab",       lua_nova_spawn_prefab);
    reg_cb("destroy_entity",     lua_nova_destroy_entity);
    reg_cb("send_event",         lua_nova_send_event);
    reg_cb("signal",             lua_nova_signal);
    reg_cb("broadcast",          lua_nova_broadcast);
    // Player
    reg_cb("get_player_health",  lua_nova_get_player_health);
    reg_cb("set_player_health",  lua_nova_set_player_health);
    reg_cb("damage_player",      lua_nova_damage_player);
    reg_cb("heal_player",        lua_nova_heal_player);
    reg_cb("get_player_pos",     lua_nova_get_player_pos);
    reg_cb("teleport_player",    lua_nova_teleport_player);
    // Shared Game State / HUD Vars / Scene / Save-Load
    reg_cb("set_var",            lua_nova_set_var);
    reg_cb("get_var",            lua_nova_get_var);
    reg_cb("loc",                lua_nova_loc);
    reg_cb("set_locale",         lua_nova_set_locale);
    reg_cb("get_locale",         lua_nova_get_locale);
    reg_cb("load_scene",         lua_nova_load_scene);
    reg_cb("play_music",         lua_nova_play_music);
    reg_cb("stop_music",         lua_nova_stop_music);
    reg_cb("set_volume",         lua_nova_set_volume);
    reg_cb("get_volume",         lua_nova_get_volume);
    reg_cb("save_game",          lua_nova_save_game);
    reg_cb("load_game",          lua_nova_load_game);
    reg_cb("find_path",          lua_nova_find_path);
    reg_cb("ui_notify",          lua_nova_ui_notify);
    reg_cb("ui_show_panel",      lua_nova_ui_show_panel);
    reg_cb("ui_hide_panel",      lua_nova_ui_hide_panel);
    reg_cb("ui_set_image",       lua_nova_ui_set_image);
    reg_cb("ui_world_marker",    lua_nova_ui_world_marker);
    reg_cb("ui_clear_markers",   lua_nova_ui_clear_markers);
    reg_cb("explode",            lua_nova_explode);
    reg_cb("spawn_fire",         lua_nova_spawn_fire);
    reg_cb("extinguish_fire",    lua_nova_extinguish_fire);

    lua_setglobal(L_, "nova");

    // Redirect print() straight into nova.log so scripts print cleanly to Output Log!
    lua_pushlightuserdata(L_, this);
    lua_pushcclosure(L_, lua_nova_log, 1);
    lua_setglobal(L_, "print");
}

void ScriptEngine::shutdown_vm() {
    instances_.clear();
    vars_.clear();
    if (L_) {
        lua_close(L_);
        L_ = nullptr;
    }
}

void ScriptEngine::release_instance_env(Instance& inst) {
    if (L_ && inst.env_ref != -1) {
        luaL_unref(L_, LUA_REGISTRYINDEX, inst.env_ref);
        inst.env_ref = -1;
    }
}

void ScriptEngine::reset_instances() {
    for (auto& [id, inst] : instances_) {
        release_instance_env(inst);
    }
    instances_.clear();
    vars_.clear();
}

void ScriptEngine::remove_entity(u64 entity_uid) {
    if (auto it = instances_.find(entity_uid); it != instances_.end()) {
        release_instance_env(it->second);
        instances_.erase(it);
    }
}

bool ScriptEngine::ensure_loaded(u64 entity_uid, const std::filesystem::path& script_path, bool force_reload) {
    if (!L_ || script_path.empty()) return false;

    std::error_code ec;
    if (!std::filesystem::exists(script_path, ec)) {
        auto& inst = instances_[entity_uid];
        inst.path = script_path;
        inst.has_error = true;
        inst.last_error = "Script file not found: " + script_path.filename().string();
        return false;
    }
    const auto mtime = std::filesystem::last_write_time(script_path, ec);

    auto& inst = instances_[entity_uid];
    const bool path_changed = (inst.path != script_path);
    const bool mtime_changed = (inst.env_ref != -1 && mtime != inst.last_mtime);
    if (!force_reload && !path_changed && !mtime_changed && inst.env_ref != -1) {
        return !inst.has_error;
    }

    // Read Lua source from disk
    std::ifstream f(script_path, std::ios::binary);
    if (!f) {
        inst.has_error = true;
        inst.last_error = "Cannot open script: " + script_path.filename().string();
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string src = ss.str();

    const bool was_loaded = (inst.env_ref != -1);
    release_instance_env(inst);
    inst.path = script_path;
    inst.last_mtime = mtime;
    inst.started = false;
    inst.has_error = false;
    inst.last_error.clear();

    // Create isolated per-entity environment table inheriting _G (so multiple entities never collide!)
    lua_newtable(L_); // env
    lua_newtable(L_); // metatable
    lua_pushglobaltable(L_);
    lua_setfield(L_, -2, "__index");
    lua_setmetatable(L_, -2);
    // Keep env_ref in registry
    lua_pushvalue(L_, -1);
    inst.env_ref = luaL_ref(L_, LUA_REGISTRYINDEX);

    const std::string chunk_name = "@" + script_path.filename().string();
    // Text-only ("t") rejects precompiled binary Lua bytecode for safety.
    if (luaL_loadbufferx(L_, src.data(), src.size(), chunk_name.c_str(), "t") != LUA_OK) {
        inst.has_error = true;
        inst.last_error = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "Lua syntax error";
        lua_pop(L_, 2); // error + env
        if (callbacks_.on_log) callbacks_.on_log("[Lua Error] " + inst.last_error);
        return false;
    }

    // Bind chunk's _ENV upvalue to our isolated per-entity env table
    lua_pushvalue(L_, -2); // env
    lua_setupvalue(L_, -2, 1);

    auto abort_hook = [](lua_State* L, lua_Debug*) {
        luaL_error(L, "Lua script exceeded instruction limit (infinite loop aborted)");
    };
    lua_sethook(L_, abort_hook, LUA_MASKCOUNT, 250000);
    const int load_rc = lua_pcall(L_, 0, 0, 0);
    lua_sethook(L_, nullptr, 0, 0);
    if (load_rc != LUA_OK) {
        inst.has_error = true;
        inst.last_error = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "Lua load error";
        lua_pop(L_, 2); // error + env
        if (callbacks_.on_log) callbacks_.on_log("[Lua Error] " + inst.last_error);
        return false;
    }
    lua_pop(L_, 1); // env

    ++inst.reload_count;
    if (was_loaded && callbacks_.on_toast) {
        callbacks_.on_toast("Hot-Reloaded Lua: " + script_path.filename().string());
    }
    return true;
}

void ScriptEngine::push_entity_table(const ScriptEntityState& e, const math::Vec3& player_pos,
                                     const ScriptInputState& input, f32 elapsed_time) {
    lua_createtable(L_, 0, 16);
    lua_pushinteger(L_, static_cast<lua_Integer>(e.entity_uid)); lua_setfield(L_, -2, "id");
    lua_pushlstring(L_, e.name.data(), e.name.size());           lua_setfield(L_, -2, "name");
    lua_pushlstring(L_, e.tag.data(), e.tag.size());             lua_setfield(L_, -2, "tag");
    push_vec3_table(L_, e.position);                             lua_setfield(L_, -2, "position");
    push_vec3_table(L_, e.rotation_deg);                         lua_setfield(L_, -2, "rotation");
    push_vec3_table(L_, e.scale);                                lua_setfield(L_, -2, "scale");
    lua_pushboolean(L_, e.visible ? 1 : 0);                      lua_setfield(L_, -2, "visible");
    lua_pushnumber(L_, e.health);                                lua_setfield(L_, -2, "health");
    lua_pushnumber(L_, e.max_health);                            lua_setfield(L_, -2, "max_health");
    lua_pushnumber(L_, e.light_intensity);                       lua_setfield(L_, -2, "light_intensity");
    lua_pushnumber(L_, e.light_range);                           lua_setfield(L_, -2, "light_range");
    push_vec3_table(L_, e.light_color);                          lua_setfield(L_, -2, "light_color");
    lua_pushnumber(L_, elapsed_time);                            lua_setfield(L_, -2, "time");

    // Player proximity & live stats
    ScriptPlayerState ps{};
    ps.position = player_pos;
    if (callbacks_.get_player_state) {
        ps = callbacks_.get_player_state();
        if (math::length(ps.position) < 1e-5f) ps.position = player_pos;
    }
    const f32 dist = math::length(player_pos - e.position);
    lua_createtable(L_, 0, 10);
    lua_pushnumber(L_, player_pos.x); lua_setfield(L_, -2, "x");
    lua_pushnumber(L_, player_pos.y); lua_setfield(L_, -2, "y");
    lua_pushnumber(L_, player_pos.z); lua_setfield(L_, -2, "z");
    lua_pushnumber(L_, dist);         lua_setfield(L_, -2, "distance");
    lua_pushnumber(L_, ps.health);    lua_setfield(L_, -2, "health");
    lua_pushnumber(L_, ps.max_health); lua_setfield(L_, -2, "max_health");
    lua_pushnumber(L_, ps.stamina);   lua_setfield(L_, -2, "stamina");
    lua_pushnumber(L_, ps.forward.x); lua_setfield(L_, -2, "fwd_x");
    lua_pushnumber(L_, ps.forward.y); lua_setfield(L_, -2, "fwd_y");
    lua_pushnumber(L_, ps.forward.z); lua_setfield(L_, -2, "fwd_z");
    lua_setfield(L_, -2, "player");

    // Live gameplay input state
    lua_createtable(L_, 0, 14);
    lua_pushboolean(L_, input.key_e ? 1 : 0);     lua_setfield(L_, -2, "key_e");
    lua_pushboolean(L_, input.key_f ? 1 : 0);     lua_setfield(L_, -2, "key_f");
    lua_pushboolean(L_, input.key_space ? 1 : 0); lua_setfield(L_, -2, "key_space");
    lua_pushboolean(L_, input.lmb ? 1 : 0);       lua_setfield(L_, -2, "lmb");
    lua_pushboolean(L_, input.rmb ? 1 : 0);       lua_setfield(L_, -2, "rmb");
    lua_pushboolean(L_, input.key_w ? 1 : 0);     lua_setfield(L_, -2, "key_w");
    lua_pushboolean(L_, input.key_a ? 1 : 0);     lua_setfield(L_, -2, "key_a");
    lua_pushboolean(L_, input.key_s ? 1 : 0);     lua_setfield(L_, -2, "key_s");
    lua_pushboolean(L_, input.key_d ? 1 : 0);     lua_setfield(L_, -2, "key_d");
    lua_pushboolean(L_, input.key_shift ? 1 : 0); lua_setfield(L_, -2, "key_shift");
    lua_pushboolean(L_, input.key_ctrl ? 1 : 0);  lua_setfield(L_, -2, "key_ctrl");
    lua_pushboolean(L_, input.key_r ? 1 : 0);     lua_setfield(L_, -2, "key_r");
    lua_pushnumber(L_, input.mouse_dx);           lua_setfield(L_, -2, "mouse_dx");
    lua_pushnumber(L_, input.mouse_dy);           lua_setfield(L_, -2, "mouse_dy");
    lua_setfield(L_, -2, "input");
}

void ScriptEngine::read_entity_table(ScriptEntityState& e, int table_idx) {
    read_vec3_field(L_, table_idx, "position", e.position);
    read_vec3_field(L_, table_idx, "rotation", e.rotation_deg);
    read_vec3_field(L_, table_idx, "scale", e.scale);
    read_vec3_field(L_, table_idx, "light_color", e.light_color);
    lua_getfield(L_, table_idx, "visible");
    if (lua_isboolean(L_, -1)) e.visible = (lua_toboolean(L_, -1) != 0);
    lua_pop(L_, 1);
    lua_getfield(L_, table_idx, "light_intensity");
    if (lua_isnumber(L_, -1)) e.light_intensity = static_cast<f32>(lua_tonumber(L_, -1));
    lua_pop(L_, 1);
    lua_getfield(L_, table_idx, "light_range");
    if (lua_isnumber(L_, -1)) e.light_range = static_cast<f32>(lua_tonumber(L_, -1));
    lua_pop(L_, 1);
    lua_getfield(L_, table_idx, "health");
    if (lua_isnumber(L_, -1)) e.health = static_cast<f32>(lua_tonumber(L_, -1));
    lua_pop(L_, 1);
    lua_getfield(L_, table_idx, "max_health");
    if (lua_isnumber(L_, -1)) e.max_health = static_cast<f32>(lua_tonumber(L_, -1));
    lua_pop(L_, 1);
    lua_getfield(L_, table_idx, "tag");
    if (lua_isstring(L_, -1)) {
        size_t len = 0;
        const char* s = lua_tolstring(L_, -1, &len);
        if (s) e.tag.assign(s, len);
    }
    lua_pop(L_, 1);
}

bool ScriptEngine::tick_entity(ScriptEntityState& entity, const std::filesystem::path& script_path,
                               const math::Vec3& player_pos, const ScriptInputState& input,
                               f32 dt, f32 elapsed_time, bool allow_hot_reload_check) {
    if (!L_ || script_path.empty()) return false;

    bool do_check = !instances_.contains(entity.entity_uid);
    if (allow_hot_reload_check) {
        hot_reload_accum_ += dt;
        if (hot_reload_accum_ >= 0.25f) {
            hot_reload_accum_ = 0.0f;
            do_check = true;
        }
    }
    if (do_check) {
        if (!ensure_loaded(entity.entity_uid, script_path, false)) return false;
    }

    auto it = instances_.find(entity.entity_uid);
    if (it == instances_.end() || it->second.has_error || it->second.env_ref == -1) return false;
    Instance& inst = it->second;

    const u64 prev_uid = current_entity_uid_;
    current_entity_uid_ = entity.entity_uid;

    lua_rawgeti(L_, LUA_REGISTRYINDEX, inst.env_ref); // stack: env
    push_entity_table(entity, player_pos, input, elapsed_time); // stack: env, self
    const int self_idx = lua_gettop(L_);

    auto abort_hook = [](lua_State* L, lua_Debug*) {
        luaL_error(L, "Lua script exceeded instruction limit (infinite loop aborted)");
    };

    // 1. Call `on_start(self)` once on first run or right after Hot-Reload
    if (!inst.started) {
        inst.started = true;
        lua_getfield(L_, self_idx - 1, "on_start");
        if (lua_isfunction(L_, -1)) {
            lua_pushvalue(L_, self_idx);
            lua_sethook(L_, abort_hook, LUA_MASKCOUNT, 250000);
            const int rc = lua_pcall(L_, 1, 0, 0);
            lua_sethook(L_, nullptr, 0, 0);
            if (rc != LUA_OK) {
                inst.has_error = true;
                inst.last_error = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "on_start runtime error";
                lua_pop(L_, 3);
                current_entity_uid_ = prev_uid;
                if (callbacks_.on_log) callbacks_.on_log("[Lua Error] " + inst.last_error);
                return false;
            }
        } else {
            lua_pop(L_, 1);
        }
    }

    // 2. Call `on_update(self, dt)` every frame
    lua_getfield(L_, self_idx - 1, "on_update");
    if (lua_isfunction(L_, -1)) {
        lua_pushvalue(L_, self_idx);
        lua_pushnumber(L_, dt);
        lua_sethook(L_, abort_hook, LUA_MASKCOUNT, 250000);
        const int rc = lua_pcall(L_, 2, 0, 0);
        lua_sethook(L_, nullptr, 0, 0);
        if (rc != LUA_OK) {
            inst.has_error = true;
            inst.last_error = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "on_update runtime error";
            lua_pop(L_, 3);
            current_entity_uid_ = prev_uid;
            if (callbacks_.on_log) callbacks_.on_log("[Lua Error] " + inst.last_error);
            return false;
        }
    } else {
        lua_pop(L_, 1);
    }

    read_entity_table(entity, self_idx);
    lua_pop(L_, 2); // self + env
    current_entity_uid_ = prev_uid;
    return true;
}

bool ScriptEngine::fire_event(ScriptEntityState& entity, const std::filesystem::path& script_path,
                              std::string_view event_fn, std::string_view arg_str, f32 arg_num,
                              const math::Vec3& player_pos, f32 elapsed_time) {
    if (!L_ || script_path.empty() || event_fn.empty()) return false;
    if (!instances_.contains(entity.entity_uid)) {
        if (!ensure_loaded(entity.entity_uid, script_path, false)) return false;
    }
    auto it = instances_.find(entity.entity_uid);
    if (it == instances_.end() || it->second.has_error || it->second.env_ref == -1) return false;
    Instance& inst = it->second;

    const u64 prev_uid = current_entity_uid_;
    current_entity_uid_ = entity.entity_uid;

    lua_rawgeti(L_, LUA_REGISTRYINDEX, inst.env_ref); // stack: env
    ScriptInputState empty_in{};
    push_entity_table(entity, player_pos, empty_in, elapsed_time); // stack: env, self
    const int self_idx = lua_gettop(L_);

    std::string fn_name(event_fn);
    lua_getfield(L_, self_idx - 1, fn_name.c_str());
    if (!lua_isfunction(L_, -1)) {
        lua_pop(L_, 3); // non-fn + self + env
        current_entity_uid_ = prev_uid;
        return false;
    }
    lua_pushvalue(L_, self_idx);
    int nargs = 1;
    if (!arg_str.empty()) {
        lua_pushlstring(L_, arg_str.data(), arg_str.size());
        ++nargs;
    } else if (arg_num != 0.0f) {
        lua_pushnumber(L_, arg_num);
        ++nargs;
    }
    auto abort_hook = [](lua_State* L, lua_Debug*) {
        luaL_error(L, "Lua event callback exceeded instruction limit");
    };
    lua_sethook(L_, abort_hook, LUA_MASKCOUNT, 250000);
    const int rc = lua_pcall(L_, nargs, 0, 0);
    lua_sethook(L_, nullptr, 0, 0);
    if (rc != LUA_OK) {
        inst.has_error = true;
        inst.last_error = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "Lua event runtime error";
        lua_pop(L_, 3);
        current_entity_uid_ = prev_uid;
        if (callbacks_.on_log) callbacks_.on_log("[Lua Event Error] " + inst.last_error);
        return false;
    }
    read_entity_table(entity, self_idx);
    lua_pop(L_, 2); // self + env
    current_entity_uid_ = prev_uid;
    return true;
}

bool ScriptEngine::run_string(std::string_view code, std::string* out_error) {
    if (!L_) return false;
    if (luaL_loadbufferx(L_, code.data(), code.size(), "@inline", "t") != LUA_OK) {
        if (out_error) *out_error = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "syntax error";
        lua_pop(L_, 1);
        return false;
    }
    auto abort_hook = [](lua_State* L, lua_Debug*) {
        luaL_error(L, "Lua inline script exceeded instruction limit");
    };
    lua_sethook(L_, abort_hook, LUA_MASKCOUNT, 250000);
    const int rc = lua_pcall(L_, 0, 0, 0);
    lua_sethook(L_, nullptr, 0, 0);
    if (rc != LUA_OK) {
        if (out_error) *out_error = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "runtime error";
        lua_pop(L_, 1);
        return false;
    }
    return true;
}

ScriptInstanceStatus ScriptEngine::status_of(u64 entity_uid) const {
    ScriptInstanceStatus st{};
    if (auto it = instances_.find(entity_uid); it != instances_.end()) {
        st.loaded = (it->second.env_ref != -1);
        st.has_error = it->second.has_error;
        st.last_error = it->second.last_error;
        st.reload_count = it->second.reload_count;
    }
    return st;
}

const char* ScriptEngine::template_filename(ScriptTemplate t) noexcept {
    switch (t) {
    case ScriptTemplate::SpinHover:      return "spin_hover.lua";
    case ScriptTemplate::ProximityDoor:  return "proximity_door.lua";
    case ScriptTemplate::FlickerLight:   return "flicker_light.lua";
    case ScriptTemplate::LookAtPlayer:   return "look_at_player.lua";
    case ScriptTemplate::KeyPickup:      return "key_pickup.lua";
    case ScriptTemplate::RaycastShooter: return "raycast_shooter.lua";
    }
    return "behavior.lua";
}

const char* ScriptEngine::template_source(ScriptTemplate t) noexcept {
    switch (t) {
    case ScriptTemplate::SpinHover:
        return R"(-- NOVA-LuminaRT Lua Gameplay Script: Smooth Hover & Spin
local base_y = 0.0
local spin_speed = 55.0
local hover_amp = 0.22
local hover_freq = 2.4

function on_start(self)
    base_y = self.position.y
    nova.log("SpinHover started on " .. self.name)
end

function on_update(self, dt)
    self.rotation.y = (self.rotation.y + spin_speed * dt) % 360.0
    self.position.y = base_y + math.sin(self.time * hover_freq) * hover_amp
end
)";
    case ScriptTemplate::ProximityDoor:
        return R"(-- NOVA-LuminaRT Lua Gameplay Script: Automatic Proximity Sliding Door
local closed_x = 0.0
local open_offset = 2.4
local trigger_dist = 3.8
local is_open = false

function on_start(self)
    closed_x = self.position.x
end

function on_update(self, dt)
    local want_open = (self.player.distance < trigger_dist)
    if want_open ~= is_open then
        is_open = want_open
        nova.play_sound(self.position.x, self.position.y, self.position.z, is_open and 1.15 or 0.85)
    end
    local target_x = is_open and (closed_x + open_offset) or closed_x
    self.position.x = nova.lerp(self.position.x, target_x, nova.clamp(dt * 5.0, 0.0, 1.0))
end
)";
    case ScriptTemplate::FlickerLight:
        return R"(-- NOVA-LuminaRT Lua Gameplay Script: Organic Flickering Point Light
local base_intensity = 14.0

function on_start(self)
    if self.light_intensity > 0.1 then
        base_intensity = self.light_intensity
    end
end

function on_update(self, dt)
    local t = self.time
    local wave = 0.65 + 0.35 * math.sin(t * 17.0) * math.cos(t * 29.0)
    local glitch = (math.sin(t * 43.0) > 0.92) and 0.18 or 1.0
    self.light_intensity = base_intensity * wave * glitch
end
)";
    case ScriptTemplate::LookAtPlayer:
        return R"(-- NOVA-LuminaRT Lua Gameplay Script: Smooth Turret / Actor Look-At Player
function on_update(self, dt)
    local dx = self.player.x - self.position.x
    local dz = self.player.z - self.position.z
    local target_yaw = math.deg(math.atan(dx, dz))
    local diff = ((target_yaw - self.rotation.y + 540.0) % 360.0) - 180.0
    self.rotation.y = self.rotation.y + diff * nova.clamp(dt * 6.5, 0.0, 1.0)
end
)";
    case ScriptTemplate::KeyPickup:
        return R"(-- NOVA-LuminaRT Lua Gameplay Script: Collectible Key / Score Pickup
-- Press [E] near this object (or walk into it) to collect, update HUD Score, and save!
local collected = false
local base_y = 0.0

function on_start(self)
    base_y = self.position.y
end

function on_update(self, dt)
    if collected then return end
    self.rotation.y = (self.rotation.y + 75.0 * dt) % 360.0
    self.position.y = base_y + math.sin(self.time * 3.0) * 0.12

    if self.player.distance < 2.2 and (self.player.distance < 1.2 or nova.was_key_pressed("E")) then
        collected = true
        local score = nova.get_var("Score", 0) + 100
        nova.set_var("Score", score)
        nova.set_var("HasKey", true)
        nova.play_sound(self.position.x, self.position.y, self.position.z, 1.35)
        nova.toast("Collected " .. self.name .. "!  Score: " .. tostring(score))
        nova.save_game("autosave")
        nova.destroy_entity(self.id)
    end
end
)";
    case ScriptTemplate::RaycastShooter:
        return R"LUA(-- NOVA-LuminaRT Lua Gameplay Script: Raycast Physics Blaster & Spawner
-- Press [F] to fire a physics raycast from the camera; press [G] to spawn an Explosive Barrel!
function on_update(self, dt)
    if nova.was_key_pressed("F") then
        local hit = nova.raycast(self.player.x, self.player.y, self.player.z,
                                 self.player.fwd_x, self.player.fwd_y, self.player.fwd_z, 80.0)
        if hit then
            nova.play_sound(hit.x, hit.y, hit.z, 1.2)
            nova.add_impulse(hit.entity_id, self.player.fwd_x * 180.0, 60.0, self.player.fwd_z * 180.0)
            nova.damage_entity(hit.entity_id, 35.0, hit.x, hit.y, hit.z,
                               self.player.fwd_x, self.player.fwd_y, self.player.fwd_z)
            nova.toast("Hit " .. hit.entity_name .. " (" .. string.format("%.1fm", hit.distance) .. ")")
        end
    end
    if nova.was_key_pressed("G") then
        local sx = self.player.x + self.player.fwd_x * 4.0
        local sy = self.player.y - 0.5
        local sz = self.player.z + self.player.fwd_z * 4.0
        nova.spawn_prefab("Explosive_Barrel", sx, sy, sz, 0.0)
    end
end
)LUA";
    }
    return "";
}

} // namespace nova::scripting
