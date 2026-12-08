#include "nova/gameplay/actor/actor_io.hpp"

#include "nova/core/fs_atomic.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <format>
#include <fstream>
#include <sstream>

namespace nova::gameplay::actor {

namespace {

std::string json_esc(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\r' || c == '\n') continue;
        else if (static_cast<unsigned char>(c) < 0x20u) out += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(c)));
        else out += c;
    }
    return out;
}

bool find_str(const std::string& line, const char* key, std::string& out) {
    const std::string pat = std::string("\"") + key + "\":\"";
    const usize p = line.find(pat);
    if (p == std::string::npos) return false;
    usize i = p + pat.size();
    std::string v;
    while (i < line.size() && line[i] != '"') {
        if (line[i] == '\\' && i + 1 < line.size()) ++i;
        v.push_back(line[i++]);
    }
    out = std::move(v);
    return true;
}

bool find_f32(const std::string& line, const char* key, f32& out) {
    const std::string pat = std::string("\"") + key + "\":";
    const usize p = line.find(pat);
    if (p == std::string::npos) return false;
    const char* s = line.c_str() + p + pat.size();
    char* end = nullptr;
    const f32 v = std::strtof(s, &end);
    if (end == s) return false;
    out = v;
    return true;
}

bool find_i32(const std::string& line, const char* key, i32& out) {
    const std::string pat = std::string("\"") + key + "\":";
    const usize p = line.find(pat);
    if (p == std::string::npos) return false;
    const char* s = line.c_str() + p + pat.size();
    char* end = nullptr;
    const long v = std::strtol(s, &end, 10);
    if (end == s) return false;
    out = static_cast<i32>(v);
    return true;
}

bool find_bool(const std::string& line, const char* key, bool& out) {
    const std::string pat = std::string("\"") + key + "\":";
    const usize p = line.find(pat);
    if (p == std::string::npos) return false;
    const std::string_view sv(line.c_str() + p + pat.size(),
                              std::min<usize>(6u, line.size() - (p + pat.size())));
    if (sv.starts_with("true")) { out = true; return true; }
    if (sv.starts_with("false")) { out = false; return true; }
    return false;
}

bool find_vec3(const std::string& line, const char* key, math::Vec3& out) {
    const std::string pat = std::string("\"") + key + "\":[";
    const usize p = line.find(pat);
    if (p == std::string::npos) return false;
    const char* cur = line.c_str() + p + pat.size();
    f32 vals[3]{out.x, out.y, out.z};
    for (int k = 0; k < 3; ++k) {
        char* end = nullptr;
        vals[k] = std::strtof(cur, &end);
        if (end == cur) return false;
        cur = end;
        if (*cur == ',') ++cur;
    }
    out = {vals[0], vals[1], vals[2]};
    return true;
}

const char* legacy_role_template_id(i32 role) noexcept {
    switch (role) {
        case 1:  return "explosive_barrel";
        case 2:  return "interactive_door";
        case 3:  return "tactical_cover";
        case 4:  return "security_turret";
        case 6:  return "keypad_switch";
        case 7:  return "trigger_zone";
        case 8:  return "enemy_guard";
        case 9:  return "medkit_pickup";
        case 10: return "elevator_platform";
        default: return nullptr;
    }
}

} // namespace

std::string serialize_actor_json(const ActorAsset& a) {
    std::ostringstream f;
    f << "{\n"
      << "  \"format\": \"NOVA_ACTOR\",\n"
      << "  \"version\": 2,\n"
      << std::format("  \"identity\": {{\"name\":\"{}\",\"category\":\"{}\",\"tag\":\"{}\",\"template\":\"{}\"}},\n",
                     json_esc(a.name), json_esc(a.category), json_esc(a.tag), json_esc(a.template_id));

    f << "  \"components\": [\n";
    bool first_comp = true;
    auto sep = [&]() {
        if (!first_comp) f << ",\n";
        first_comp = false;
    };

    if (a.visual) {
        sep();
        f << std::format("    {{\"comp\":\"visual\",\"casts_shadow\":{},\"vis_play\":{}}}",
                         a.visual->casts_shadow ? "true" : "false", a.visual->visible_in_play ? "true" : "false");
        for (const auto& pt : a.visual->parts) {
            sep();
            f << std::format(
                "    {{\"comp\":\"visual_part\",\"name\":\"{}\",\"mtag\":\"{}\",\"src\":\"{}\",\"mat\":\"{}\","
                "\"pos\":[{:.4f},{:.4f},{:.4f}],\"rot\":[{:.2f},{:.2f},{:.2f}],\"scl\":[{:.4f},{:.4f},{:.4f}],"
                "\"is_light\":{},\"lcol\":[{:.3f},{:.3f},{:.3f}],\"lint\":{:.3f},\"lrng\":{:.3f}}}",
                json_esc(pt.name), json_esc(pt.mesh_tag), json_esc(pt.source_path), json_esc(pt.material_path),
                pt.local_pos.x, pt.local_pos.y, pt.local_pos.z,
                pt.local_rot_deg.x, pt.local_rot_deg.y, pt.local_rot_deg.z,
                pt.local_scale.x, pt.local_scale.y, pt.local_scale.z,
                pt.is_light ? "true" : "false",
                pt.light_color.x, pt.light_color.y, pt.light_color.z,
                pt.light_intensity, pt.light_range);
        }
    }
    if (a.physics) {
        sep();
        f << std::format("    {{\"comp\":\"physics\",\"col\":{},\"body\":{},\"shape\":{},\"pmat\":{},\"mass\":{:.2f}}}",
                         a.physics->has_collider ? "true" : "false", a.physics->body_type,
                         a.physics->shape, a.physics->material_preset, a.physics->mass);
    }
    if (a.health) {
        sep();
        f << std::format("    {{\"comp\":\"health\",\"max_hp\":{:.2f},\"destr\":{},\"expl\":{},\"br\":{:.2f},\"tnt\":{:.2f}}}",
                         a.health->max_health, a.health->destructible ? "true" : "false",
                         a.health->explosive ? "true" : "false", a.health->blast_radius, a.health->blast_tnt_kg);
    }
    if (a.motion) {
        sep();
        f << std::format("    {{\"comp\":\"motion\",\"mode\":{},\"amt\":{:.3f},\"spd\":{:.3f},\"start_open\":{}}}",
                         static_cast<int>(a.motion->mode), a.motion->open_amount,
                         a.motion->open_speed, a.motion->start_open ? "true" : "false");
    }
    if (a.interaction) {
        sep();
        f << std::format("    {{\"comp\":\"interaction\",\"inter\":{},\"prompt\":\"{}\",\"rad\":{:.2f},\"auto\":{},\"lock\":{},\"once\":{},\"heal\":{:.2f},\"respawn\":{:.2f}}}",
                         a.interaction->interactable ? "true" : "false", json_esc(a.interaction->prompt),
                         a.interaction->trigger_radius, a.interaction->auto_trigger ? "true" : "false",
                         a.interaction->locked ? "true" : "false", a.interaction->one_shot ? "true" : "false",
                         a.interaction->pickup_heal, a.interaction->respawn_sec);
    }
    if (a.animator) {
        sep();
        f << std::format("    {{\"comp\":\"animator\",\"manifest\":\"{}\",\"clip\":\"{}\",\"armed\":{}}}",
                         json_esc(a.animator->manifest_path), json_esc(a.animator->default_clip),
                         a.animator->armed_by_default ? "true" : "false");
    }
    if (a.ragdoll) {
        sep();
        f << std::format("    {{\"comp\":\"ragdoll\",\"on_death\":{},\"muscle\":{:.3f},\"recover\":{:.2f}}}",
                         a.ragdoll->activate_on_death ? "true" : "false", a.ragdoll->muscle_strength,
                         a.ragdoll->recover_after_sec);
    }
    if (a.audio) {
        sep();
        f << "    {\"comp\":\"audio\"}";
        for (const auto& s : a.audio->slots) {
            sep();
            f << std::format("    {{\"comp\":\"audio_slot\",\"slot\":\"{}\",\"path\":\"{}\",\"vol\":{:.3f},\"pitch\":{:.3f}{}}}",
                             json_esc(s.slot), json_esc(s.asset_path), s.volume, s.pitch,
                             s.bus.empty() ? std::string() : std::format(",\"bus\":\"{}\"", json_esc(s.bus)));
        }
    }
    if (a.vfx) {
        sep();
        f << "    {\"comp\":\"vfx\"}";
        for (const auto& s : a.vfx->slots) {
            sep();
            f << std::format("    {{\"comp\":\"vfx_slot\",\"slot\":\"{}\",\"preset\":\"{}\",\"scl\":{:.3f}}}",
                             json_esc(s.slot), json_esc(s.preset), s.scale);
        }
    }
    if (a.ui_widget) {
        sep();
        f << std::format("    {{\"comp\":\"ui\",\"prompt\":{},\"hp\":{},\"alert\":{},\"lbl\":\"{}\"}}",
                         a.ui_widget->show_interact_prompt ? "true" : "false",
                         a.ui_widget->show_health_bar ? "true" : "false",
                         a.ui_widget->show_alert_badge ? "true" : "false",
                         json_esc(a.ui_widget->world_label));
    }
    if (a.ai) {
        sep();
        const AiBrainSettings& b = a.ai->brain;
        f << std::format("    {{\"comp\":\"ai\",\"guard\":{},\"cover\":{},\"vault\":{},\"sensor\":{},\"arc\":{:.2f},\"rng\":{:.2f},\"spd\":{:.2f},\"pawn\":\"{}\"",
                         a.ai->spawn_guard_on_play ? "true" : "false", a.ai->cover_slot ? "true" : "false",
                         a.ai->vaultable ? "true" : "false", a.ai->sensor_cone ? "true" : "false",
                         a.ai->scan_arc_deg, a.ai->scan_range, a.ai->scan_speed, json_esc(a.ai->pawn_asset));
        f << std::format(",\"vis\":{:.2f},\"fov\":{:.2f},\"hear\":{:.2f},\"react\":{:.3f},\"bhp\":{:.2f},\"dmg\":{:.2f},"
                         "\"frng\":{:.2f},\"acc\":{:.3f},\"srch\":{:.2f},\"mem\":{:.2f},\"pmode\":\"{}\",\"prad\":{:.2f},"
                         "\"pwait\":{:.2f},\"ploop\":{},\"pts\":\"{}\",\"flee\":{},\"fleehp\":{:.3f}}}",
                         b.vision_range, b.vision_fov_deg, b.hearing_radius, b.reaction_time, b.health, b.damage,
                         b.fire_range, b.accuracy_deg, b.search_time, b.memory_time, patrol_mode_name(b.patrol_mode),
                         b.patrol_radius, b.patrol_wait, b.patrol_loop ? "true" : "false",
                         patrol_points_to_text(b.patrol_points), b.flee ? "true" : "false", b.flee_health);
    }
    if (a.script) {
        sep();
        f << std::format("    {{\"comp\":\"script\",\"path\":\"{}\",\"on\":{},\"ed\":{}}}",
                         json_esc(a.script->script_path), a.script->enabled ? "true" : "false",
                         a.script->run_in_editor ? "true" : "false");
    }
    for (const auto& raw : a.unknown_components) {
        sep();
        f << "    " << raw;
    }
    f << "\n  ],\n  \"variables\": [\n";
    for (usize i = 0; i < a.variables.size(); ++i) {
        const auto& v = a.variables[i];
        f << std::format(
            "    {{\"var\":\"{}\",\"lbl\":\"{}\",\"unit\":\"{}\",\"type\":{},\"fv\":{:.3f},\"fmin\":{:.3f},\"fmax\":{:.3f},\"bv\":{},\"sv\":\"{}\",\"exp\":{}}}{}\n",
            json_esc(v.name), json_esc(v.label), json_esc(v.unit), static_cast<int>(v.type),
            v.f_val, v.f_min, v.f_max, v.b_val ? "true" : "false", json_esc(v.s_val),
            v.exposed ? "true" : "false", (i + 1u < a.variables.size()) ? "," : "");
    }
    f << "  ],\n  \"graph\": [\n";
    for (usize i = 0; i < a.graph.rules.size(); ++i) {
        const auto& r = a.graph.rules[i];
        // Condition only when set, so rules without one keep their exact pre-condition text.
        const std::string cond = r.condition == ActorCondition::None
            ? std::string{}
            : std::format(",\"cond\":\"{}\",\"cv\":{:.3f}{}", actor_condition_name(r.condition), r.condition_value,
                          r.condition_var.empty() ? std::string{} : std::format(",\"cvar\":\"{}\"", json_esc(r.condition_var)));
        std::string rep = r.timer_repeat ? std::string(",\"rep\":true") : std::string{};
        if (r.condition2 != ActorCondition::None) {
            rep += std::format(",\"cond2\":\"{}\",\"cv2\":{:.3f}", actor_condition_name(r.condition2), r.condition2_value);
            if (!r.condition2_var.empty()) rep += std::format(",\"cvar2\":\"{}\"", json_esc(r.condition2_var));
            if (r.condition_or) rep += ",\"cor\":true";
        }
        f << std::format(
            "    {{\"rule\":{},\"ev\":\"{}\",\"ftag\":\"{}\",\"dly\":{:.3f},\"once\":{},\"cmd\":\"{}\",\"as\":\"{}\",\"an\":{:.3f},\"ts\":{},\"nx\":{:.1f},\"ny\":{:.1f}{}}}{}\n",
            r.id, actor_event_name(r.trigger), json_esc(r.filter_tag), r.delay_sec,
            r.one_shot ? "true" : "false", actor_command_name(r.command),
            json_esc(r.command_arg_str), r.command_arg_num, r.target_slot,
            r.node_x, r.node_y, cond + rep, (i + 1u < a.graph.rules.size()) ? "," : "");
    }
    f << "  ]";
    for (const auto& [key, raw] : a.unknown_fields) {
        f << ",\n  \"" << json_esc(key) << "\": " << raw;
    }
    f << "\n}\n";
    return f.str();
}

bool detail::deserialize_actor_lines(std::string_view json, ActorAsset& out) {
    out = ActorAsset{};
    std::istringstream ss{std::string(json)};
    std::string line;
    bool is_actor_v2 = false;
    bool is_legacy_prefab = false;
    bool legacy_seeded = false;
    usize legacy_parts_read = 0;

    while (std::getline(ss, line)) {
        if (line.find("\"NOVA_ACTOR\"") != std::string::npos) { is_actor_v2 = true; continue; }
        if (line.find("\"NOVA_SMART_ACTOR\"") != std::string::npos) { is_legacy_prefab = true; continue; }

        // ---- v2 NOVA_ACTOR lines ----
        if (line.find("\"identity\":") != std::string::npos) {
            (void)find_str(line, "name", out.name);
            (void)find_str(line, "category", out.category);
            (void)find_str(line, "tag", out.tag);
            (void)find_str(line, "template", out.template_id);
            continue;
        }
        std::string comp;
        if (find_str(line, "comp", comp)) {
            if (comp == "visual") {
                if (!out.visual) out.visual = VisualComponent{};
                (void)find_bool(line, "casts_shadow", out.visual->casts_shadow);
                (void)find_bool(line, "vis_play", out.visual->visible_in_play);
            } else if (comp == "visual_part") {
                if (!out.visual) out.visual = VisualComponent{};
                VisualPart pt{};
                (void)find_str(line, "name", pt.name);
                (void)find_str(line, "mtag", pt.mesh_tag);
                (void)find_str(line, "src", pt.source_path);
                (void)find_str(line, "mat", pt.material_path);
                (void)find_vec3(line, "pos", pt.local_pos);
                (void)find_vec3(line, "rot", pt.local_rot_deg);
                (void)find_vec3(line, "scl", pt.local_scale);
                (void)find_bool(line, "is_light", pt.is_light);
                (void)find_vec3(line, "lcol", pt.light_color);
                (void)find_f32(line, "lint", pt.light_intensity);
                (void)find_f32(line, "lrng", pt.light_range);
                out.visual->parts.push_back(std::move(pt));
            } else if (comp == "physics") {
                PhysicsComponent p{};
                i32 b = 0, sh = 0, pm = 1;
                (void)find_bool(line, "col", p.has_collider);
                if (find_i32(line, "body", b)) p.body_type = static_cast<u8>(b);
                if (find_i32(line, "shape", sh)) p.shape = static_cast<u8>(sh);
                if (find_i32(line, "pmat", pm)) p.material_preset = static_cast<u8>(pm);
                (void)find_f32(line, "mass", p.mass);
                out.physics = p;
            } else if (comp == "health") {
                HealthComponent h{};
                (void)find_f32(line, "max_hp", h.max_health);
                (void)find_bool(line, "destr", h.destructible);
                (void)find_bool(line, "expl", h.explosive);
                (void)find_f32(line, "br", h.blast_radius);
                (void)find_f32(line, "tnt", h.blast_tnt_kg);
                out.health = h;
            } else if (comp == "motion") {
                MotionComponent m{};
                i32 md = 0;
                if (find_i32(line, "mode", md)) m.mode = static_cast<MotionMode>(md);
                (void)find_f32(line, "amt", m.open_amount);
                (void)find_f32(line, "spd", m.open_speed);
                (void)find_bool(line, "start_open", m.start_open);
                out.motion = m;
            } else if (comp == "interaction") {
                InteractionComponent ic{};
                (void)find_bool(line, "inter", ic.interactable);
                (void)find_str(line, "prompt", ic.prompt);
                (void)find_f32(line, "rad", ic.trigger_radius);
                (void)find_bool(line, "auto", ic.auto_trigger);
                (void)find_bool(line, "lock", ic.locked);
                (void)find_bool(line, "once", ic.one_shot);
                (void)find_f32(line, "heal", ic.pickup_heal);
                (void)find_f32(line, "respawn", ic.respawn_sec);
                out.interaction = std::move(ic);
            } else if (comp == "animator") {
                AnimatorComponent an{};
                (void)find_str(line, "manifest", an.manifest_path);
                (void)find_str(line, "clip", an.default_clip);
                (void)find_bool(line, "armed", an.armed_by_default);
                out.animator = std::move(an);
            } else if (comp == "ragdoll") {
                RagdollComponent rg{};
                (void)find_bool(line, "on_death", rg.activate_on_death);
                (void)find_f32(line, "muscle", rg.muscle_strength);
                (void)find_f32(line, "recover", rg.recover_after_sec);
                out.ragdoll = rg;
            } else if (comp == "audio") {
                if (!out.audio) out.audio = AudioComponent{};
            } else if (comp == "audio_slot") {
                if (!out.audio) out.audio = AudioComponent{};
                AudioSlot s{};
                (void)find_str(line, "slot", s.slot);
                (void)find_str(line, "path", s.asset_path);
                (void)find_f32(line, "vol", s.volume);
                (void)find_f32(line, "pitch", s.pitch);
                (void)find_str(line, "bus", s.bus);
                out.audio->slots.push_back(std::move(s));
            } else if (comp == "vfx") {
                if (!out.vfx) out.vfx = VfxComponent{};
            } else if (comp == "vfx_slot") {
                if (!out.vfx) out.vfx = VfxComponent{};
                VfxSlot s{};
                (void)find_str(line, "slot", s.slot);
                (void)find_str(line, "preset", s.preset);
                (void)find_f32(line, "scl", s.scale);
                out.vfx->slots.push_back(std::move(s));
            } else if (comp == "ui") {
                UiWidgetComponent u{};
                (void)find_bool(line, "prompt", u.show_interact_prompt);
                (void)find_bool(line, "hp", u.show_health_bar);
                (void)find_bool(line, "alert", u.show_alert_badge);
                (void)find_str(line, "lbl", u.world_label);
                out.ui_widget = std::move(u);
            } else if (comp == "ai") {
                AiComponent ai{};
                (void)find_bool(line, "guard", ai.spawn_guard_on_play);
                (void)find_bool(line, "cover", ai.cover_slot);
                (void)find_bool(line, "vault", ai.vaultable);
                (void)find_bool(line, "sensor", ai.sensor_cone);
                (void)find_f32(line, "arc", ai.scan_arc_deg);
                (void)find_f32(line, "rng", ai.scan_range);
                (void)find_f32(line, "spd", ai.scan_speed);
                (void)find_str(line, "pawn", ai.pawn_asset);
                AiBrainSettings& b = ai.brain;
                (void)find_f32(line, "vis", b.vision_range);
                (void)find_f32(line, "fov", b.vision_fov_deg);
                (void)find_f32(line, "hear", b.hearing_radius);
                (void)find_f32(line, "react", b.reaction_time);
                (void)find_f32(line, "bhp", b.health);
                (void)find_f32(line, "dmg", b.damage);
                (void)find_f32(line, "frng", b.fire_range);
                (void)find_f32(line, "acc", b.accuracy_deg);
                (void)find_f32(line, "srch", b.search_time);
                (void)find_f32(line, "mem", b.memory_time);
                std::string pm, pts;
                if (find_str(line, "pmode", pm)) b.patrol_mode = patrol_mode_from_name(pm);
                (void)find_f32(line, "prad", b.patrol_radius);
                (void)find_f32(line, "pwait", b.patrol_wait);
                (void)find_bool(line, "ploop", b.patrol_loop);
                if (find_str(line, "pts", pts)) b.patrol_points = patrol_points_from_text(pts);
                (void)find_bool(line, "flee", b.flee);
                (void)find_f32(line, "fleehp", b.flee_health);
                out.ai = ai;
            } else if (comp == "script") {
                ScriptComponent sc{};
                (void)find_str(line, "path", sc.script_path);
                (void)find_bool(line, "on", sc.enabled);
                (void)find_bool(line, "ed", sc.run_in_editor);
                out.script = std::move(sc);
            }
            continue;
        }
        std::string vname;
        if (find_str(line, "var", vname)) {
            ActorVariable v{};
            v.name = std::move(vname);
            (void)find_str(line, "lbl", v.label);
            (void)find_str(line, "unit", v.unit);
            i32 t = 0;
            if (find_i32(line, "type", t)) v.type = static_cast<ActorVarType>(t);
            (void)find_f32(line, "fv", v.f_val);
            (void)find_f32(line, "fmin", v.f_min);
            (void)find_f32(line, "fmax", v.f_max);
            (void)find_bool(line, "bv", v.b_val);
            (void)find_str(line, "sv", v.s_val);
            (void)find_bool(line, "exp", v.exposed);
            out.variables.push_back(std::move(v));
            continue;
        }
        i32 rid = 0;
        if (find_i32(line, "rule", rid)) {
            std::string evs, cmds;
            (void)find_str(line, "ev", evs);
            (void)find_str(line, "cmd", cmds);
            ActorGraphRule r{};
            r.id = static_cast<u32>(rid);
            r.trigger = parse_actor_event(evs);
            r.command = parse_actor_command(cmds);
            (void)find_str(line, "ftag", r.filter_tag);
            (void)find_f32(line, "dly", r.delay_sec);
            (void)find_bool(line, "once", r.one_shot);
            (void)find_str(line, "as", r.command_arg_str);
            (void)find_f32(line, "an", r.command_arg_num);
            i32 ts = 0;
            if (find_i32(line, "ts", ts)) r.target_slot = static_cast<u8>(ts);
            (void)find_f32(line, "nx", r.node_x);
            (void)find_f32(line, "ny", r.node_y);
            std::string conds;
            if (find_str(line, "cond", conds)) r.condition = actor_condition_from_name(conds);
            (void)find_f32(line, "cv", r.condition_value);
            (void)find_str(line, "cvar", r.condition_var);
            (void)find_bool(line, "rep", r.timer_repeat);
            std::string conds2;
            if (find_str(line, "cond2", conds2)) r.condition2 = actor_condition_from_name(conds2);
            (void)find_f32(line, "cv2", r.condition2_value);
            (void)find_str(line, "cvar2", r.condition2_var);
            (void)find_bool(line, "cor", r.condition_or);
            out.graph.rules.push_back(std::move(r));
            continue;
        }

        // ---- Legacy .nova.prefab.json auto-migration ----
        if (line.find("\"builtin_spawner\"") != std::string::npos) {
            std::string spawner;
            if (find_str(line, "builtin_spawner", spawner) && !spawner.empty()) {
                is_legacy_prefab = true;
                (void)find_str(line, "name", out.name);
                out.category = "Showcase";
                out.tag = spawner;
                if (!out.visual) out.visual = VisualComponent{};
                VisualPart pt{};
                pt.name = out.name.empty() ? spawner : out.name;
                pt.mesh_tag = spawner;
                out.visual->parts.push_back(std::move(pt));
                ++legacy_parts_read;
                continue;
            }
        }
        if (is_legacy_prefab && !legacy_seeded) {
            i32 role = 0;
            if (find_i32(line, "role", role)) {
                if (const char* tid = legacy_role_template_id(role)) {
                    const std::string prev_name = out.name;
                    out = make_actor_template(tid);
                    if (prev_name != "NewActor" && !prev_name.empty()) out.name = prev_name;
                    if (out.visual) out.visual->parts.clear();
                    legacy_seeded = true;
                }
            }
        }
        if (is_legacy_prefab && line.find("\"mesh_tag\"") != std::string::npos) {
            if (!out.visual) out.visual = VisualComponent{};
            VisualPart pt{};
            (void)find_str(line, "name", pt.name);
            if ((out.name == "NewActor" || legacy_parts_read == 0u) && !pt.name.empty()) out.name = pt.name;
            (void)find_str(line, "mesh_tag", pt.mesh_tag);
            (void)find_str(line, "source", pt.source_path);
            (void)find_str(line, "mat_asset", pt.material_path);
            (void)find_vec3(line, "pos", pt.local_pos);
            (void)find_vec3(line, "rot", pt.local_rot_deg);
            (void)find_vec3(line, "scale", pt.local_scale);
            i32 pkind = 0;
            (void)find_i32(line, "kind", pkind);
            if (pkind == 3 || pt.mesh_tag == "light") {
                pt.is_light = true;
                (void)find_vec3(line, "light_color", pt.light_color);
                (void)find_f32(line, "light_intensity", pt.light_intensity);
                (void)find_f32(line, "light_range", pt.light_range);
            }
            out.visual->parts.push_back(std::move(pt));

            // Only the primary part (index 0) carries the actor's gameplay properties; secondary parts
            // (e.g. beacon lights) contain default placeholder values and must not overwrite them.
            if (legacy_parts_read == 0u) {
                bool col = false;
                (void)find_bool(line, "collider", col);
                if (col || out.physics) {
                    PhysicsComponent p = out.physics.value_or(PhysicsComponent{});
                    p.has_collider = col;
                    i32 b = p.body_type, sh = p.shape, pm = p.material_preset;
                    if (find_i32(line, "body", b)) p.body_type = static_cast<u8>(std::clamp(b, 0, 2));
                    if (find_i32(line, "shape", sh)) p.shape = static_cast<u8>(std::clamp(sh, 0, 3));
                    if (find_i32(line, "pmat", pm)) p.material_preset = static_cast<u8>(std::clamp(pm, 0, 5));
                    (void)find_f32(line, "mass", p.mass);
                    out.physics = p;
                }

                bool destr = false, expl = false, inter = false, auto_tr = false, cov = false, vlt = false;
                (void)find_bool(line, "destr", destr);
                (void)find_bool(line, "expl", expl);
                (void)find_bool(line, "inter", inter);
                (void)find_bool(line, "auto_trig", auto_tr);
                (void)find_bool(line, "cover", cov);
                (void)find_bool(line, "vault", vlt);
                if (destr || expl || out.health) {
                    HealthComponent h = out.health.value_or(HealthComponent{});
                    (void)find_f32(line, "max_hp", h.max_health);
                    if (destr || expl) {
                        h.destructible = destr;
                        h.explosive = expl;
                    }
                    (void)find_f32(line, "blast_r", h.blast_radius);
                    (void)find_f32(line, "blast_tnt", h.blast_tnt_kg);
                    out.health = h;
                }
                if (out.motion) {
                    bool slide = false;
                    if (find_bool(line, "slide", slide) && slide && out.motion->mode == MotionMode::Hinge) {
                        out.motion->mode = MotionMode::Slide;
                    }
                    (void)find_f32(line, "open_amt", out.motion->open_amount);
                    (void)find_f32(line, "open_spd", out.motion->open_speed);
                }
                if (inter || auto_tr || out.interaction) {
                    InteractionComponent ic = out.interaction.value_or(InteractionComponent{});
                    ic.interactable = inter;
                    if (inter) (void)find_str(line, "prompt", ic.prompt);
                    (void)find_f32(line, "trig_r", ic.trigger_radius);
                    ic.auto_trigger = auto_tr;
                    (void)find_bool(line, "locked_a", ic.locked);
                    (void)find_bool(line, "once", ic.one_shot);
                    out.interaction = std::move(ic);
                }
                if (cov || vlt || out.ai) {
                    AiComponent ai = out.ai.value_or(AiComponent{});
                    ai.cover_slot = cov;
                    ai.vaultable = vlt;
                    (void)find_f32(line, "scan_arc", ai.scan_arc_deg);
                    (void)find_f32(line, "scan_rng", ai.scan_range);
                    (void)find_f32(line, "scan_spd", ai.scan_speed);
                    out.ai = ai;
                }
                std::string spath;
                if (find_str(line, "script", spath) && !spath.empty()) {
                    ScriptComponent sc = out.script.value_or(ScriptComponent{});
                    sc.script_path = std::move(spath);
                    (void)find_bool(line, "script_on", sc.enabled);
                    (void)find_bool(line, "script_ed", sc.run_in_editor);
                    out.script = std::move(sc);
                }
            }
            ++legacy_parts_read;
        }
    }
    // Files saved before ids were made unique can contain 0 / duplicate rule ids.
    (void)out.graph.normalize_rule_ids();
    return is_actor_v2 || (is_legacy_prefab && out.visual.has_value());
}

// ---- Structured reader (real JSON, any formatting / key order) ------------------------------------
// The app builds without exceptions, so only nlohmann's non-throwing surface is used: parse(..., false),
// find(), is_*() checks before every get, and dump() with error_handler_t::replace.
namespace {

using Json = nlohmann::json;

std::string dump_compact(const Json& j) {
    return j.dump(-1, ' ', false, Json::error_handler_t::replace);
}

bool rd(const Json& o, const char* key, std::string& out) {
    const auto it = o.find(key);
    if (it == o.end() || !it->is_string()) return false;
    out = it->get_ref<const std::string&>();
    return true;
}

bool rd(const Json& o, const char* key, f32& out) {
    const auto it = o.find(key);
    if (it == o.end() || !it->is_number()) return false;
    out = static_cast<f32>(it->get<double>());
    return true;
}

bool rd(const Json& o, const char* key, bool& out) {
    const auto it = o.find(key);
    if (it == o.end() || !it->is_boolean()) return false;
    out = it->get<bool>();
    return true;
}

bool rd_int(const Json& o, const char* key, i32& out) {
    const auto it = o.find(key);
    if (it == o.end() || !it->is_number()) return false;
    const double v = it->get<double>();
    if (!(v >= -2147483648.0 && v <= 2147483647.0)) return false;
    out = static_cast<i32>(v);
    return true;
}

bool rd(const Json& o, const char* key, math::Vec3& out) {
    const auto it = o.find(key);
    if (it == o.end() || !it->is_array() || it->size() < 3u) return false;
    const Json& a = *it;
    if (!a[0].is_number() || !a[1].is_number() || !a[2].is_number()) return false;
    out = math::Vec3{static_cast<f32>(a[0].get<double>()), static_cast<f32>(a[1].get<double>()),
                     static_cast<f32>(a[2].get<double>())};
    return true;
}

u8 clamp_u8(i32 v) { return static_cast<u8>(std::clamp(v, 0, 255)); }

// Mirrors the line reader field-for-field so both paths produce identical assets for v2 files.
bool read_component(const Json& c, ActorAsset& out) {
    std::string comp;
    if (!rd(c, "comp", comp)) return false;
    if (comp == "visual") {
        if (!out.visual) out.visual = VisualComponent{};
        (void)rd(c, "casts_shadow", out.visual->casts_shadow);
        (void)rd(c, "vis_play", out.visual->visible_in_play);
    } else if (comp == "visual_part") {
        if (!out.visual) out.visual = VisualComponent{};
        VisualPart pt{};
        (void)rd(c, "name", pt.name);
        (void)rd(c, "mtag", pt.mesh_tag);
        (void)rd(c, "src", pt.source_path);
        (void)rd(c, "mat", pt.material_path);
        (void)rd(c, "pos", pt.local_pos);
        (void)rd(c, "rot", pt.local_rot_deg);
        (void)rd(c, "scl", pt.local_scale);
        (void)rd(c, "is_light", pt.is_light);
        (void)rd(c, "lcol", pt.light_color);
        (void)rd(c, "lint", pt.light_intensity);
        (void)rd(c, "lrng", pt.light_range);
        out.visual->parts.push_back(std::move(pt));
    } else if (comp == "physics") {
        PhysicsComponent p{};
        i32 v = 0;
        (void)rd(c, "col", p.has_collider);
        if (rd_int(c, "body", v)) p.body_type = clamp_u8(v);
        if (rd_int(c, "shape", v)) p.shape = clamp_u8(v);
        if (rd_int(c, "pmat", v)) p.material_preset = clamp_u8(v);
        (void)rd(c, "mass", p.mass);
        out.physics = p;
    } else if (comp == "health") {
        HealthComponent h{};
        (void)rd(c, "max_hp", h.max_health);
        (void)rd(c, "destr", h.destructible);
        (void)rd(c, "expl", h.explosive);
        (void)rd(c, "br", h.blast_radius);
        (void)rd(c, "tnt", h.blast_tnt_kg);
        out.health = h;
    } else if (comp == "motion") {
        MotionComponent m{};
        i32 md = 0;
        if (rd_int(c, "mode", md)) m.mode = static_cast<MotionMode>(std::clamp(md, 0, 3));
        (void)rd(c, "amt", m.open_amount);
        (void)rd(c, "spd", m.open_speed);
        (void)rd(c, "start_open", m.start_open);
        out.motion = m;
    } else if (comp == "interaction") {
        InteractionComponent ic{};
        (void)rd(c, "inter", ic.interactable);
        (void)rd(c, "prompt", ic.prompt);
        (void)rd(c, "rad", ic.trigger_radius);
        (void)rd(c, "auto", ic.auto_trigger);
        (void)rd(c, "lock", ic.locked);
        (void)rd(c, "once", ic.one_shot);
        (void)rd(c, "heal", ic.pickup_heal);
        (void)rd(c, "respawn", ic.respawn_sec);
        out.interaction = std::move(ic);
    } else if (comp == "animator") {
        AnimatorComponent an{};
        (void)rd(c, "manifest", an.manifest_path);
        (void)rd(c, "clip", an.default_clip);
        (void)rd(c, "armed", an.armed_by_default);
        out.animator = std::move(an);
    } else if (comp == "ragdoll") {
        RagdollComponent rg{};
        (void)rd(c, "on_death", rg.activate_on_death);
        (void)rd(c, "muscle", rg.muscle_strength);
        (void)rd(c, "recover", rg.recover_after_sec);
        out.ragdoll = rg;
    } else if (comp == "audio") {
        if (!out.audio) out.audio = AudioComponent{};
    } else if (comp == "audio_slot") {
        if (!out.audio) out.audio = AudioComponent{};
        AudioSlot s{};
        (void)rd(c, "slot", s.slot);
        (void)rd(c, "path", s.asset_path);
        (void)rd(c, "vol", s.volume);
        (void)rd(c, "pitch", s.pitch);
        (void)rd(c, "bus", s.bus);
        out.audio->slots.push_back(std::move(s));
    } else if (comp == "vfx") {
        if (!out.vfx) out.vfx = VfxComponent{};
    } else if (comp == "vfx_slot") {
        if (!out.vfx) out.vfx = VfxComponent{};
        VfxSlot s{};
        (void)rd(c, "slot", s.slot);
        (void)rd(c, "preset", s.preset);
        (void)rd(c, "scl", s.scale);
        out.vfx->slots.push_back(std::move(s));
    } else if (comp == "ui") {
        UiWidgetComponent u{};
        (void)rd(c, "prompt", u.show_interact_prompt);
        (void)rd(c, "hp", u.show_health_bar);
        (void)rd(c, "alert", u.show_alert_badge);
        (void)rd(c, "lbl", u.world_label);
        out.ui_widget = std::move(u);
    } else if (comp == "ai") {
        AiComponent ai{};
        (void)rd(c, "guard", ai.spawn_guard_on_play);
        (void)rd(c, "cover", ai.cover_slot);
        (void)rd(c, "vault", ai.vaultable);
        (void)rd(c, "sensor", ai.sensor_cone);
        (void)rd(c, "arc", ai.scan_arc_deg);
        (void)rd(c, "rng", ai.scan_range);
        (void)rd(c, "spd", ai.scan_speed);
        (void)rd(c, "pawn", ai.pawn_asset);
        AiBrainSettings& b = ai.brain;
        (void)rd(c, "vis", b.vision_range);
        (void)rd(c, "fov", b.vision_fov_deg);
        (void)rd(c, "hear", b.hearing_radius);
        (void)rd(c, "react", b.reaction_time);
        (void)rd(c, "bhp", b.health);
        (void)rd(c, "dmg", b.damage);
        (void)rd(c, "frng", b.fire_range);
        (void)rd(c, "acc", b.accuracy_deg);
        (void)rd(c, "srch", b.search_time);
        (void)rd(c, "mem", b.memory_time);
        std::string pm, pts;
        if (rd(c, "pmode", pm)) b.patrol_mode = patrol_mode_from_name(pm);
        (void)rd(c, "prad", b.patrol_radius);
        (void)rd(c, "pwait", b.patrol_wait);
        (void)rd(c, "ploop", b.patrol_loop);
        if (rd(c, "pts", pts)) b.patrol_points = patrol_points_from_text(pts);
        (void)rd(c, "flee", b.flee);
        (void)rd(c, "fleehp", b.flee_health);
        out.ai = ai;
    } else if (comp == "script") {
        ScriptComponent sc{};
        (void)rd(c, "path", sc.script_path);
        (void)rd(c, "on", sc.enabled);
        (void)rd(c, "ed", sc.run_in_editor);
        out.script = std::move(sc);
    } else {
        return false; // unknown: caller preserves it verbatim
    }
    return true;
}

bool read_actor_document(const Json& doc, ActorAsset& out, ActorLoadReport& rep) {
    out = ActorAsset{};
    i32 ver = 0;
    if (rd_int(doc, "version", ver) && ver > 0) out.source_version = static_cast<u32>(ver);
    rep.file_version = out.source_version;
    rep.newer_than_build = out.source_version > kActorFormatVersion;

    if (const auto it = doc.find("identity"); it != doc.end() && it->is_object()) {
        (void)rd(*it, "name", out.name);
        (void)rd(*it, "category", out.category);
        (void)rd(*it, "tag", out.tag);
        (void)rd(*it, "template", out.template_id);
    }
    if (const auto it = doc.find("components"); it != doc.end() && it->is_array()) {
        for (const Json& c : *it) {
            if (!c.is_object()) continue;
            if (!read_component(c, out)) out.unknown_components.push_back(dump_compact(c));
        }
    }
    if (const auto it = doc.find("variables"); it != doc.end() && it->is_array()) {
        for (const Json& vj : *it) {
            ActorVariable v{};
            if (!vj.is_object() || !rd(vj, "var", v.name)) continue;
            (void)rd(vj, "lbl", v.label);
            (void)rd(vj, "unit", v.unit);
            i32 t = 0;
            if (rd_int(vj, "type", t)) v.type = static_cast<ActorVarType>(std::clamp(t, 0, 3));
            (void)rd(vj, "fv", v.f_val);
            (void)rd(vj, "fmin", v.f_min);
            (void)rd(vj, "fmax", v.f_max);
            (void)rd(vj, "bv", v.b_val);
            (void)rd(vj, "sv", v.s_val);
            (void)rd(vj, "exp", v.exposed);
            out.variables.push_back(std::move(v));
        }
    }
    if (const auto it = doc.find("graph"); it != doc.end() && it->is_array()) {
        for (const Json& rj : *it) {
            i32 rid = 0;
            if (!rj.is_object() || !rd_int(rj, "rule", rid)) continue;
            std::string evs, cmds;
            (void)rd(rj, "ev", evs);
            (void)rd(rj, "cmd", cmds);
            ActorGraphRule r{};
            r.id = static_cast<u32>(std::max(rid, 0));
            r.trigger = parse_actor_event(evs);
            r.command = parse_actor_command(cmds);
            (void)rd(rj, "ftag", r.filter_tag);
            (void)rd(rj, "dly", r.delay_sec);
            (void)rd(rj, "once", r.one_shot);
            (void)rd(rj, "as", r.command_arg_str);
            (void)rd(rj, "an", r.command_arg_num);
            i32 ts = 0;
            if (rd_int(rj, "ts", ts)) r.target_slot = clamp_u8(ts);
            (void)rd(rj, "nx", r.node_x);
            (void)rd(rj, "ny", r.node_y);
            std::string conds;
            if (rd(rj, "cond", conds)) r.condition = actor_condition_from_name(conds);
            (void)rd(rj, "cv", r.condition_value);
            (void)rd(rj, "cvar", r.condition_var);
            (void)rd(rj, "rep", r.timer_repeat);
            std::string conds2;
            if (rd(rj, "cond2", conds2)) r.condition2 = actor_condition_from_name(conds2);
            (void)rd(rj, "cv2", r.condition2_value);
            (void)rd(rj, "cvar2", r.condition2_var);
            (void)rd(rj, "cor", r.condition_or);
            out.graph.rules.push_back(std::move(r));
        }
    }
    static constexpr std::string_view kKnown[] = {"format", "version", "identity", "components", "variables", "graph"};
    for (auto it = doc.begin(); it != doc.end(); ++it) {
        if (std::find(std::begin(kKnown), std::end(kKnown), it.key()) != std::end(kKnown)) continue;
        out.unknown_fields.emplace_back(it.key(), dump_compact(it.value()));
    }
    (void)out.graph.normalize_rule_ids();
    rep.unknown_components = out.unknown_components.size();
    rep.unknown_fields = out.unknown_fields.size();
    return true;
}

} // namespace

bool deserialize_actor_json(std::string_view json, ActorAsset& out_asset) {
    return deserialize_actor_json(json, out_asset, nullptr);
}

bool deserialize_actor_json(std::string_view json, ActorAsset& out_asset, ActorLoadReport* report) {
    ActorLoadReport local{};
    ActorLoadReport& rep = report ? *report : local;
    rep = ActorLoadReport{};

    const Json doc = Json::parse(json.begin(), json.end(), nullptr, /*allow_exceptions=*/false);
    std::string format;
    if (!doc.is_discarded() && doc.is_object() && rd(doc, "format", format) && format == "NOVA_ACTOR") {
        rep.used_json_parser = true;
        return read_actor_document(doc, out_asset, rep);
    }
    // Legacy NOVA_SMART_ACTOR prefabs (frozen format) and anything that is not valid JSON keep the
    // original reader, so every file that loaded before this change still loads the same way.
    if (detail::deserialize_actor_lines(json, out_asset)) {
        i32 ver = 0;
        if (!doc.is_discarded() && doc.is_object() && rd_int(doc, "version", ver) && ver > 0) {
            rep.file_version = static_cast<u32>(ver);
        }
        return true;
    }
    rep.error = doc.is_discarded() ? "not valid JSON and not a recognised NOVA actor/prefab layout"
                                   : "missing \"format\": \"NOVA_ACTOR\" (or legacy NOVA_SMART_ACTOR prefab parts)";
    return false;
}

bool save_actor_file(const std::filesystem::path& path, const ActorAsset& asset) {
    const std::string data = serialize_actor_json(asset);
    // No .bak here: it would show up as clutter in the Content Browser next to every actor.
    return core::write_file_atomic(path, data).has_value();
}

bool load_actor_file(const std::filesystem::path& path, ActorAsset& out_asset) {
    return load_actor_file(path, out_asset, nullptr);
}

bool load_actor_file(const std::filesystem::path& path, ActorAsset& out_asset, ActorLoadReport* report) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (report) report->error = "cannot open " + path.filename().string();
        return false;
    }
    std::ostringstream buf;
    buf << f.rdbuf();
    return deserialize_actor_json(buf.str(), out_asset, report);
}

} // namespace nova::gameplay::actor
