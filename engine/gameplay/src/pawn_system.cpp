#include "nova/gameplay/pawn_system.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace nova::gameplay {

namespace {

std::string json_esc(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else out.push_back(c);
    }
    return out;
}

std::string make_rel_path(const std::string& raw, const std::filesystem::path& assets_root) {
    if (raw.empty() || assets_root.empty()) return raw;
    std::error_code ec;
    const auto rel = std::filesystem::relative(std::filesystem::path(raw), assets_root, ec);
    if (!ec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0) {
        return rel.generic_string();
    }
    return raw;
}

std::filesystem::path resolve_asset_path(const std::string& rel_or_abs, const std::filesystem::path& assets_root) {
    std::filesystem::path p(rel_or_abs);
    if (p.is_absolute() || assets_root.empty()) return p;
    return assets_root / p;
}

bool find_key(std::string_view obj, std::string_view key, usize& out_pos) {
    const std::string pat = "\"" + std::string(key) + "\"";
    usize p = 0;
    while ((p = obj.find(pat, p)) != std::string_view::npos) {
        p += pat.size();
        while (p < obj.size() && std::isspace(static_cast<unsigned char>(obj[p]))) ++p;
        if (p < obj.size() && obj[p] == ':') {
            ++p;
            while (p < obj.size() && std::isspace(static_cast<unsigned char>(obj[p]))) ++p;
            out_pos = p;
            return true;
        }
    }
    return false;
}

bool read_str(std::string_view obj, std::string_view key, std::string& out) {
    usize p = 0;
    if (!find_key(obj, key, p) || p >= obj.size() || obj[p] != '"') return false;
    ++p;
    out.clear();
    while (p < obj.size()) {
        char c = obj[p++];
        if (c == '\\' && p < obj.size()) {
            out.push_back(obj[p++]);
        } else if (c == '"') {
            return true;
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool read_f32(std::string_view obj, std::string_view key, f32& out) {
    usize p = 0;
    if (!find_key(obj, key, p) || p >= obj.size()) return false;
    char* end = nullptr;
    const f32 v = std::strtof(obj.data() + p, &end);
    if (end == obj.data() + p) return false;
    out = v;
    return true;
}

bool read_i32(std::string_view obj, std::string_view key, i32& out) {
    usize p = 0;
    if (!find_key(obj, key, p) || p >= obj.size()) return false;
    char* end = nullptr;
    const long v = std::strtol(obj.data() + p, &end, 10);
    if (end == obj.data() + p) return false;
    out = static_cast<i32>(v);
    return true;
}

bool read_bool(std::string_view obj, std::string_view key, bool& out) {
    usize p = 0;
    if (!find_key(obj, key, p) || p >= obj.size()) return false;
    if (obj.substr(p, 4) == "true") { out = true; return true; }
    if (obj.substr(p, 5) == "false") { out = false; return true; }
    return false;
}

bool extract_block(std::string_view text, usize open_pos, char open_ch, char close_ch, std::string_view& out) {
    if (open_pos >= text.size() || text[open_pos] != open_ch) return false;
    int depth = 0;
    bool in_str = false;
    for (usize i = open_pos; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"' && (i == 0 || text[i - 1] != '\\')) {
            in_str = !in_str;
            continue;
        }
        if (in_str) continue;
        if (c == open_ch) ++depth;
        else if (c == close_ch) {
            --depth;
            if (depth == 0) {
                out = text.substr(open_pos, i - open_pos + 1);
                return true;
            }
        }
    }
    return false;
}

} // namespace

PawnSystem::PawnSystem() {
    apply_preset(PawnPresetTemplate::FpsTacticalShooter);
}

void PawnSystem::apply_preset(PawnPresetTemplate preset) {
    blueprint.build_preset(preset, &movement, &camera);
    state.tps_blend = is_third_person(camera.perspective) ? 1.0f : 0.0f;
}

void PawnSystem::begin_play(const Vec3& feet_pos, f32 yaw_rad) {
    audio_events_.clear();
    action_events_.clear();
    signal_queue_.clear();
    controller.spawn(feet_pos, yaw_rad, movement, camera, state);
    blueprint.reset_runtime();
    play_started_ = true;

    BpExecContext ctx;
    ctx.move_cfg = &movement;
    ctx.cam_cfg = &camera;
    ctx.audio_cfg = &audio;
    ctx.state = &state;
    ctx.animator = &animator;
    ctx.audio_events = &audio_events_;
    ctx.action_events = &action_events_;
    ctx.dt = 0.016f;
    blueprint.trigger_event(BpNodeKind::EventOnPlayStart, ctx);
}

void PawnSystem::tick(f32 dt, const PawnInputState& input, const PawnWorldQuery& world) {
    audio_events_.clear();
    action_events_.clear();
    anim_notifies_.clear();

    if (!play_started_) {
        begin_play(state.feet_pos, state.look_yaw);
    }

    // 1. Character movement, collisions & spring-arm camera
    controller.tick(dt, input, movement, camera, world, state, audio_events_);

    // 2. Character animation state machine, crossfades, Adaptive Multi-Surface Foot IK, sockets & clip notifies
    const usize n_ctrl_events = audio_events_.size();
    std::vector<WorldBoxCollider> foot_boxes;
    if (world.gather_colliders && animator.foot_ik_enabled) {
        world.gather_colliders(foot_boxes);
    }
    FootGroundQuery foot_q;
    if (world.raycast || world.ground_height || !foot_boxes.empty()) {
        foot_q = [&world, &foot_boxes](f32 x, f32 z, f32 ref_y, f32& out_y, Vec3& out_normal) -> bool {
            bool found = false;
            f32 best_y = -1e9f;
            Vec3 best_n{0.0f, 1.0f, 0.0f};

            // Priority 1: Exact Jolt BVH / Mesh / Dynamic Prop raycast (preserves true 3D triangle normal!)
            if (world.raycast) {
                const RaycastHit h = world.raycast({x, ref_y + 0.75f, z}, {0.0f, -1.0f, 0.0f}, 1.85f);
                if (h.hit && h.normal.y > 0.35f &&
                    h.point.y >= ref_y - 0.90f && h.point.y <= ref_y + 0.70f) {
                    best_y = h.point.y;
                    best_n = math::normalize(h.normal);
                    found = true;
                }
            }

            // Priority 2: Non-Jolt studio / village box colliders (stairs, platforms, crates, props)
            for (const WorldBoxCollider& b : foot_boxes) {
                const f32 top_y = b.center.y + b.half_extents.y;
                if (top_y < ref_y - 0.85f || top_y > ref_y + 0.65f) continue;
                const f32 dx = x - b.center.x;
                const f32 dz = z - b.center.z;
                const f32 cy = std::cos(-b.yaw_rad);
                const f32 sy = std::sin(-b.yaw_rad);
                const f32 lx = dx * cy - dz * sy;
                const f32 lz = dx * sy + dz * cy;
                if (std::abs(lx) <= b.half_extents.x && std::abs(lz) <= b.half_extents.z) {
                    if (!found || top_y > best_y + 0.01f) {
                        best_y = top_y;
                        best_n = {0.0f, 1.0f, 0.0f};
                        found = true;
                    }
                }
            }

            // Priority 3: Terrain / Heightfield fallback with 3-point finite-difference slope normal!
            // Keep +0.015m margin so a terrain query echoing the same static mesh height never clobbers Jolt's normal.
            if (world.ground_height) {
                const f32 gy = world.ground_height(x, z);
                if (!found || (gy > best_y + 0.015f && gy <= ref_y + 0.65f)) {
                    best_y = gy;
                    constexpr f32 eps = 0.08f;
                    const f32 gx = world.ground_height(x + eps, z) - world.ground_height(x - eps, z);
                    const f32 gz = world.ground_height(x, z + eps) - world.ground_height(x, z - eps);
                    // Only treat finite-diff slope as smooth if there's no sudden vertical step discontinuity!
                    if (std::abs(gx) < 0.28f && std::abs(gz) < 0.28f) {
                        best_n = math::normalize(Vec3{-gx, 2.0f * eps, -gz});
                    } else {
                        best_n = {0.0f, 1.0f, 0.0f};
                    }
                    found = true;
                }
            }

            if (found) {
                out_y = best_y;
                out_normal = best_n;
            }
            return found;
        };
    }
    animator.update(dt, state, audio_events_, foot_q);
    anim_notifies_ = animator.fired_notifies();
    // Clip-synced footsteps replace the controller's distance-based fallback (otherwise every step plays twice).
    {
        auto is_foot = [](const PawnAudioEvent& e) {
            return e.cue == PawnAudioCue::FootstepLeft || e.cue == PawnAudioCue::FootstepRight;
        };
        bool anim_foot = false;
        for (usize i = n_ctrl_events; i < audio_events_.size(); ++i) anim_foot = anim_foot || is_foot(audio_events_[i]);
        if (anim_foot) {
            for (usize i = std::min(n_ctrl_events, audio_events_.size()); i-- > 0;) {
                if (is_foot(audio_events_[i])) audio_events_.erase(audio_events_.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
    }

    // 3. Visual Blueprint Graph execution & live wire pulse dispatch
    BpExecContext ctx;
    ctx.move_cfg = &movement;
    ctx.cam_cfg = &camera;
    ctx.audio_cfg = &audio;
    ctx.state = &state;
    ctx.animator = &animator;
    ctx.audio_events = &audio_events_;
    ctx.action_events = &action_events_;
    ctx.dt = dt;
    const bool armed_before_bp = animator.is_armed();
    blueprint.tick_and_dispatch(ctx);
    // Key 1 always draws / holsters: if no Blueprint node handled the key this tick, toggle here.
    if (state.ev_holster_toggled && animator.is_armed() == armed_before_bp && !animator.armed_switch_pending()) {
        animator.set_armed(!armed_before_bp);
    }
    sync_armed_movement();
    // HUD / menu buttons pressed since the last tick (data-nova-cmd="bp:<name>")
    if (!ui_command_queue_.empty()) {
        const std::vector<std::string> cmds = std::move(ui_command_queue_);
        ui_command_queue_.clear();
        for (const std::string& c : cmds) blueprint.trigger_named_event(BpNodeKind::EventOnUiCommand, c, ctx);
    }
    // Signals sent to the player by Smart Actor rules (target Player, Emit Signal <name>)
    if (!signal_queue_.empty()) {
        const std::vector<std::string> sigs = std::move(signal_queue_);
        signal_queue_.clear();
        for (const std::string& s : sigs) blueprint.trigger_named_event(BpNodeKind::EventOnSignal, s, ctx);
    }
    // Dispatch clip-synced AnimNotifies into Blueprint named event nodes
    for (const FiredAnimNotify& fn : anim_notifies_) {
        if (fn.kind == AnimNotifyKind::BlueprintEvent ||
            fn.kind == AnimNotifyKind::Custom ||
            fn.kind == AnimNotifyKind::Hitbox) {
            blueprint.trigger_named_event(BpNodeKind::EventOnUiCommand, fn.event_name, ctx);
        }
    }

    // Apply audio config master gain & custom wav overrides
    if (!audio.enabled) {
        audio_events_.clear();
    } else {
        for (PawnAudioEvent& ev : audio_events_) {
            const usize ci = static_cast<usize>(ev.cue);
            if (ci < kPawnAudioCueCount) {
                ev.volume *= audio.master_volume * audio.cue_volumes[ci];
                if (ev.custom_wav_path.empty() && !audio.wav_paths[ci].empty()) {
                    ev.custom_wav_path = audio.wav_paths[ci];
                }
            }
        }
    }
}

void PawnSystem::tick_editor_preview(f32 dt, AnimSlot preview_slot) {
    audio_events_.clear();
    if (!animator.has_character()) return;
    if (preview_slot != AnimSlot::Count && preview_slot != state.active_anim_slot) {
        animator.trigger_slot_override(preview_slot, 0.14f, 1.0f);
        state.active_anim_slot = preview_slot;
    }
    PawnRuntimeState preview_st = state;
    preview_st.grounded = true;
    preview_st.horizontal_speed = (preview_slot == AnimSlot::Walk)     ? movement.walk_speed
                                : (preview_slot == AnimSlot::Run)      ? movement.run_speed
                                : (preview_slot == AnimSlot::Sprint)   ? movement.sprint_speed
                                : (preview_slot == AnimSlot::CrouchWalk) ? movement.crouch_speed
                                                                       : 0.0f;
    preview_st.is_sprinting = (preview_slot == AnimSlot::Sprint);
    preview_st.is_crouching = (preview_slot == AnimSlot::CrouchIdle || preview_slot == AnimSlot::CrouchWalk);
    preview_st.is_sliding = (preview_slot == AnimSlot::Slide);
    if (preview_slot == AnimSlot::JumpStart || preview_slot == AnimSlot::Fall) {
        preview_st.grounded = false;
    }
    animator.update(dt, preview_st, audio_events_);
    state.active_state_name = preview_st.active_state_name;
    state.active_clip_time = preview_st.active_clip_time;
    state.active_clip_duration = preview_st.active_clip_duration;
}

void PawnSystem::tick_anim_graph_pad(f32 dt, f32 pad_x, f32 pad_y, bool grounded, bool sprinting,
                                     bool crouching, bool sliding, bool aiming) {
    audio_events_.clear();
    if (!animator.has_character()) return;
    const f32 max_spd = std::max(movement.sprint_speed, 7.2f);
    const f32 v_fwd = std::clamp(pad_y, -1.0f, 1.0f) * max_spd;
    const f32 v_right = std::clamp(pad_x, -1.0f, 1.0f) * max_spd;
    const f32 hspd = std::hypot(v_fwd, v_right);

    PawnRuntimeState preview_st = state;
    preview_st.body_yaw = 0.0f;
    preview_st.velocity = {v_fwd, grounded ? 0.0f : -2.5f, v_right};
    preview_st.horizontal_speed = hspd;
    preview_st.grounded = grounded;
    preview_st.is_sprinting = sprinting || (hspd > std::max(movement.run_speed + 0.8f, 5.8f));
    preview_st.is_crouching = crouching;
    preview_st.is_sliding = sliding;
    preview_st.is_aiming = aiming;
    animator.update(dt, preview_st, audio_events_);
    state.active_state_name = preview_st.active_state_name;
    state.active_anim_slot = preview_st.active_anim_slot;
    state.active_clip_time = preview_st.active_clip_time;
    state.active_clip_duration = preview_st.active_clip_duration;
    state.horizontal_speed = hspd;
}

bool PawnSystem::evaluate_character_skinning(std::vector<std::vector<renderer::Vertex>>& out_prim_vertices) const {
    const bool hide_head = camera.hide_head_bone_in_fps && (state.tps_blend < 0.25f);
    return animator.evaluate_skinning(out_prim_vertices, hide_head);
}

bool PawnSystem::save_pawn_asset(const std::filesystem::path& path, const std::filesystem::path& assets_root) const {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;

    std::ostringstream ss;
    ss << "{\n";
    ss << "  \"format\": \"nova_pawn_v1\",\n";
    ss << "  \"pawn_name\": \"" << json_esc(pawn_name) << "\",\n";
    ss << "  \"character_glb\": \"" << json_esc(make_rel_path(animator.character_path(), assets_root)) << "\",\n";
    ss << "  \"target_height\": " << animator.target_height() << ",\n";

    // Movement config
    ss << "  \"movement\": {\n";
    ss << "    \"walk_speed\": " << movement.walk_speed << ",\n";
    ss << "    \"run_speed\": " << movement.run_speed << ",\n";
    ss << "    \"sprint_speed\": " << movement.sprint_speed << ",\n";
    ss << "    \"crouch_speed\": " << movement.crouch_speed << ",\n";
    ss << "    \"slide_speed\": " << movement.slide_speed << ",\n";
    ss << "    \"jump_height\": " << movement.jump_height << ",\n";
    ss << "    \"gravity\": " << movement.gravity << ",\n";
    ss << "    \"coyote_time\": " << movement.coyote_time << ",\n";
    ss << "    \"max_air_jumps\": " << movement.max_air_jumps << ",\n";
    ss << "    \"tps_rotation\": " << static_cast<int>(movement.tps_rotation) << ",\n";
    ss << "    \"turn_in_place\": " << (movement.tps_turn_in_place ? "true" : "false") << ",\n";
    ss << "    \"turn_in_place_deg\": " << movement.turn_in_place_threshold_deg << ",\n";
    ss << "    \"enable_stamina\": " << (movement.enable_stamina ? "true" : "false") << "\n";
    ss << "  },\n";

    // Camera config
    ss << "  \"camera\": {\n";
    ss << "    \"perspective\": " << static_cast<int>(camera.perspective) << ",\n";
    ss << "    \"preferred_tps\": " << static_cast<int>(camera.preferred_tps) << ",\n";
    ss << "    \"allow_toggle\": " << (camera.allow_perspective_toggle ? "true" : "false") << ",\n";
    ss << "    \"fps_eye_height\": " << camera.fps_eye_height << ",\n";
    ss << "    \"fps_fov_deg\": " << camera.fps_fov_deg << ",\n";
    ss << "    \"ads_fov_deg\": " << camera.ads_fov_deg << ",\n";
    ss << "    \"tps_distance\": " << camera.tps_distance << ",\n";
    ss << "    \"tps_shoulder_x\": " << camera.tps_shoulder_x << ",\n";
    ss << "    \"tps_shoulder_y\": " << camera.tps_shoulder_y << ",\n";
    ss << "    \"tps_fov_deg\": " << camera.tps_fov_deg << ",\n";
    ss << "    \"tps_lag_speed\": " << camera.tps_lag_speed << ",\n";
    ss << "    \"head_bob\": " << camera.head_bob_amplitude << "\n";
    ss << "  },\n";

    // Audio config
    ss << "  \"audio\": {\n";
    ss << "    \"enabled\": " << (audio.enabled ? "true" : "false") << ",\n";
    ss << "    \"master_volume\": " << audio.master_volume << ",\n";
    ss << "    \"cues\": [\n";
    for (usize i = 0; i < kPawnAudioCueCount; ++i) {
        ss << "      {\"cue\":" << i << ",\"vol\":" << audio.cue_volumes[i]
           << ",\"wav\":\"" << json_esc(make_rel_path(audio.wav_paths[i], assets_root)) << "\"}";
        if (i + 1 < kPawnAudioCueCount) ss << ",";
        ss << "\n";
    }
    ss << "    ]\n";
    ss << "  },\n";

    // External animation GLB sources (deduplicated)
    std::vector<std::string> ext_sources;
    std::unordered_set<std::string> seen;
    for (const CharacterAnimClip& c : animator.clips()) {
        if (!c.source_file.empty() && !c.armed) {
            const std::string rel = make_rel_path(c.source_file, assets_root);
            if (seen.insert(rel).second) {
                ext_sources.push_back(rel);
            }
        }
    }
    ss << "  \"armed_pack\": \"" << json_esc(make_rel_path(armed_pack_path, assets_root)) << "\",\n";
    ss << "  \"external_anim_glbs\": [";
    for (usize i = 0; i < ext_sources.size(); ++i) {
        if (i > 0) ss << ", ";
        ss << "\"" << json_esc(ext_sources[i]) << "\"";
    }
    ss << "],\n";

    // Slot bindings
    ss << "  \"anim_slots\": [\n";
    const auto& slots = animator.unarmed_slot_bindings(); // the armed set comes back from "armed_pack"
    bool first_slot = true;
    for (usize i = 0; i < kAnimSlotCount; ++i) {
        if (slots[i].clip_index < 0) continue;
        if (!first_slot) ss << ",\n";
        first_slot = false;
        ss << "    {\"slot\":" << i
           << ",\"clip\":" << slots[i].clip_index
           << ",\"rate\":" << slots[i].play_rate
           << ",\"blend\":" << slots[i].blend_in_sec
           << ",\"loop\":" << (slots[i].loop ? "true" : "false")
           << ",\"speed\":" << slots[i].authored_speed << "}";
    }
    ss << "\n  ],\n";

    // Foot IK & Clip-Synced Animation Notifies
    ss << "  \"foot_ik_enabled\": " << (animator.foot_ik_enabled ? "true" : "false") << ",\n";
    ss << "  \"foot_ik_max_reach\": " << animator.foot_ik_max_reach << ",\n";
    ss << "  \"foot_ik_blend_speed\": " << animator.foot_ik_blend_speed << ",\n";
    ss << "  \"foot_ik_lift_fade\": " << animator.foot_ik_lift_fade << ",\n";
    ss << "  \"joint_limits_enabled\": " << (animator.joint_limits_enabled ? "true" : "false") << ",\n";
    ss << "  \"joint_limits_strength\": " << animator.joint_limits_strength << ",\n";
    ss << "  \"arm_spread_deg\": " << animator.arm_spread_deg << ",\n";
    ss << "  \"arm_spread_move\": " << animator.arm_spread_move << ",\n";
    ss << "  \"anim_notifies\": [\n";
    const auto& notifs = animator.notifies();
    for (usize i = 0; i < notifs.size(); ++i) {
        const AnimNotify& n = notifs[i];
        ss << "    {\"clip\":\"" << json_esc(n.clip_name)
           << "\",\"phase\":" << n.phase
           << ",\"kind\":" << static_cast<int>(n.kind)
           << ",\"event\":\"" << json_esc(n.event_name)
           << "\",\"param_str\":\"" << json_esc(n.param_str)
           << "\",\"param_float\":" << n.param_float
           << ",\"enabled\":" << (n.enabled ? "true" : "false") << "}";
        if (i + 1 < notifs.size()) ss << ",";
        ss << "\n";
    }
    ss << "  ],\n";

    // Visual Animation State Machine (nodes + transitions)
    ss << "  \"anim_states\": [\n";
    const auto& sts = animator.states();
    for (usize i = 0; i < sts.size(); ++i) {
        const AnimStateNode& s = sts[i];
        ss << "    {\"name\":\"" << json_esc(s.name)
           << "\",\"slot\":" << static_cast<int>(s.slot)
           << ",\"x\":" << s.graph_pos.x
           << ",\"y\":" << s.graph_pos.y
           << ",\"rate\":" << s.speed_scale
           << ",\"scale_v\":" << (s.scale_by_velocity ? "true" : "false")
           << ",\"ref_speed\":" << s.reference_speed
           << ",\"loop\":" << (s.loop ? "true" : "false")
           << ",\"steps\":" << (s.emit_footsteps ? "true" : "false") << "}";
        if (i + 1 < sts.size()) ss << ",";
        ss << "\n";
    }
    ss << "  ],\n";
    ss << "  \"anim_transitions\": [\n";
    const auto& trs = animator.transitions();
    for (usize i = 0; i < trs.size(); ++i) {
        const AnimTransitionRule& r = trs[i];
        ss << "    {\"from\":" << r.from_state
           << ",\"to\":" << r.to_state
           << ",\"cond\":" << static_cast<int>(r.condition)
           << ",\"thresh\":" << r.threshold
           << ",\"neg\":" << (r.negate ? "true" : "false")
           << ",\"blend\":" << r.blend_duration
           << ",\"prio\":" << r.priority << "}";
        if (i + 1 < trs.size()) ss << ",";
        ss << "\n";
    }
    ss << "  ],\n";

    // Blueprint graph
    ss << "  \"blueprint\": " << blueprint.to_json() << "\n";
    ss << "}\n";

    const std::string data = ss.str();
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    return ofs.good();
}

bool PawnSystem::load_locomotion_pack(const std::filesystem::path& manifest_path, std::string* out_error) {
    auto fail = [&](std::string msg) {
        if (out_error) *out_error = std::move(msg);
        return false;
    };
    std::ifstream ifs(manifest_path, std::ios::binary);
    if (!ifs) return fail("Could not open " + manifest_path.string());
    std::ostringstream buf;
    buf << ifs.rdbuf();
    const std::string text = buf.str();
    const std::string_view sv(text);

    std::string glb;
    if (!read_str(sv, "unified_character_glb", glb) || glb.empty()) {
        return fail("Manifest has no \"unified_character_glb\"");
    }
    std::string err;
    if (!animator.load_character_glb(manifest_path.parent_path() / glb, animator.target_height(), &err)) {
        return fail("Character: " + err);
    }

    // Bind every clip to its slot by role (names in the .glb are matched case-insensitively).
    struct RoleSlot {
        std::string_view role;
        AnimSlot slot;
    };
    static constexpr RoleSlot kRoles[] = {
        {"idle", AnimSlot::Idle},           {"walk_fwd", AnimSlot::Walk},        {"run_fwd", AnimSlot::Run},
        {"walk_back", AnimSlot::WalkBack},  {"walk_left", AnimSlot::StrafeLeft}, {"walk_right", AnimSlot::StrafeRight},
        {"run_left", AnimSlot::RunLeft},    {"run_right", AnimSlot::RunRight},   {"run_back", AnimSlot::RunBack},
        {"sprint", AnimSlot::Sprint},
        {"turn_l90", AnimSlot::TurnLeft90}, {"turn_r90", AnimSlot::TurnRight90},
        {"turn_left", AnimSlot::TurnLeft180}, {"turn_right", AnimSlot::TurnRight180},
        {"jump", AnimSlot::JumpStart},      {"fall", AnimSlot::Fall},            {"land", AnimSlot::Land},
        {"aim_idle", AnimSlot::AimIdle},    {"aim", AnimSlot::AimIdle},          {"idle_combat", AnimSlot::AimIdle},
        {"attack_light", AnimSlot::Melee},  {"attack_heavy", AnimSlot::Custom0},
        {"block", AnimSlot::Custom1},       {"hit_react", AnimSlot::Custom2},    {"taunt", AnimSlot::Custom3},
    };
    // Start clean: auto-binding by name may have guessed differently.
    for (AnimSlotBinding& b : animator.slot_bindings()) b.clip_index = -1;
    f32 walk_speed = 0.0f, run_speed = 0.0f;
    int bound = 0;
    usize pos = 0;
    if (find_key(sv, "clips", pos)) {
        std::string_view arr;
        if (extract_block(sv, pos, '[', ']', arr)) {
            usize cur = 1;
            while (cur < arr.size()) {
                const usize ob = arr.find('{', cur);
                if (ob == std::string_view::npos) break;
                std::string_view obj;
                if (!extract_block(arr, ob, '{', '}', obj)) break;
                cur = ob + obj.size();
                std::string name, role;
                read_str(obj, "name", name);
                read_str(obj, "role", role);
                bool loop = true;
                read_bool(obj, "loop", loop);
                f32 spd = 0.0f;
                read_f32(obj, "speed_mps", spd);
                i32 ci = animator.find_clip(name);
                if (ci < 0) {
                    std::string clip_glb;
                    if (read_str(obj, "clip_glb", clip_glb) && !clip_glb.empty()) {
                        const std::filesystem::path cp = manifest_path.parent_path() / clip_glb;
                        std::string ierr;
                        if (std::filesystem::exists(cp)) {
                            (void)animator.import_animations_from_glb(cp, AnimSlot::Count, &ierr);
                            ci = animator.find_clip(name);
                        }
                    }
                }
                if (ci < 0) continue;
                for (const RoleSlot& rs : kRoles) {
                    if (rs.role != role) continue;
                    const bool is_turn = rs.slot == AnimSlot::TurnLeft90 || rs.slot == AnimSlot::TurnRight90 ||
                                         rs.slot == AnimSlot::TurnLeft180 || rs.slot == AnimSlot::TurnRight180;
                    animator.bind_slot(rs.slot, ci, 1.0f, is_turn ? 0.12f : 0.18f);
                    AnimSlotBinding& b = animator.slot_bindings()[static_cast<usize>(rs.slot)];
                    b.loop = loop;
                    b.authored_speed = std::max(0.0f, spd);
                    b.lock_root_xz = true;
                    ++bound;
                    if (rs.slot == AnimSlot::Walk) walk_speed = spd;
                    if (rs.slot == AnimSlot::Run) run_speed = spd;
                    break;
                }
            }
        }
    }
    if (bound == 0) return fail("No clip in the manifest matched a clip inside " + glb);


    // Balanced, responsive TPS movement speeds (animation playback rate auto-scales to authored clip speeds -> zero foot slide!)
    movement.walk_speed = 2.25f;
    movement.run_speed = 4.85f;
    movement.sprint_speed = 6.80f;
    movement.crouch_speed = 2.20f;
    movement.aim_speed_multiplier = 1.0f; // aiming already uses walk_speed -> no double slowdown!
    if (walk_speed > 0.1f) {
        animator.set_state_reference_speed("Walk", walk_speed);
    }
    if (run_speed > 0.1f) {
        animator.set_state_reference_speed("Run", run_speed);
        animator.set_state_reference_speed("Sprint", run_speed); // sprint reuses the run clip, faster
    }
    apply_clip_speeds(); // clip capture speeds win over the defaults above: no foot sliding in any direction

    // Recommended TPS side (over-the-shoulder) camera
    if (find_key(sv, "recommended_tps_side_camera", pos)) {
        std::string_view blk;
        if (extract_block(sv, pos, '{', '}', blk)) {
            read_f32(blk, "arm_length_m", camera.tps_distance);
            read_f32(blk, "shoulder_offset_x_m", camera.tps_shoulder_x);
            read_f32(blk, "pivot_height_y_m", camera.tps_pivot_height);
            bool orient = true, strafe = true, turn = true;
            read_bool(blk, "orient_character_to_camera_yaw", orient);
            read_bool(blk, "use_strafe_blendspace", strafe);
            read_bool(blk, "use_turn_in_place", turn);
            movement.tps_rotation = orient ? RotationPolicy::StrafeToCamera : RotationPolicy::OrientToMovement;
            animator.directional_locomotion = strafe;
            movement.tps_turn_in_place = turn;
            camera.perspective = CameraPerspective::ThirdPersonRight;
            camera.preferred_tps = CameraPerspective::ThirdPersonRight;
        }
    }
    read_str(sv, "pack_name", pawn_name);

    // Pose Editor corrections + weapon grip of this pack (optional file next to the manifest)
    {
        std::string pf;
        const std::filesystem::path pp = read_str(sv, "pose_corrections", pf) && !pf.empty()
            ? manifest_path.parent_path() / std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(pf.data()), pf.size()))
            : manifest_path.parent_path() / "NOVA_pose_corrections.nova.pose.json";
        pose_file_path = pp.generic_string();
        std::error_code pec;
        if (std::filesystem::exists(pp, pec)) (void)animator.load_pose_corrections(pp);
    }

    // Armed (pistol) set for the same character: H draws / holsters. Failure leaves the unarmed pack working.
    armed_pack_path.clear();
    weapon_model_path.clear();
    {
        std::string armed;
        if (read_str(sv, "armed_pack", armed) && !armed.empty()) {
            const std::filesystem::path ap = manifest_path.parent_path() /
                std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(armed.data()), armed.size()));
            (void)load_armed_pack(ap);
        }
    }
    {
        std::string wm;
        if (read_str(sv, "weapon_model", wm) && !wm.empty()) {
            std::filesystem::path wp = manifest_path.parent_path() /
                std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(wm.data()), wm.size()));
            std::error_code ec;
            if (!std::filesystem::exists(wp, ec)) {
                const std::filesystem::path alt = manifest_path.parent_path().parent_path() / wm;
                if (std::filesystem::exists(alt, ec)) wp = alt;
                else {
                    const std::filesystem::path alt2 = manifest_path.parent_path().parent_path().parent_path() / wm;
                    if (std::filesystem::exists(alt2, ec)) wp = alt2;
                }
            }
            if (std::filesystem::exists(wp, ec)) {
                weapon_model_path = wp.lexically_normal().generic_string();
            }
        }
    }
    return true;
}

bool PawnSystem::retarget_locomotion_pack(const std::filesystem::path& manifest_path, std::string* out_error) {
    auto fail = [&](std::string msg) {
        if (out_error) *out_error = std::move(msg);
        return false;
    };
    if (!animator.has_character()) {
        return fail("Load a target character model first before retargeting a locomotion pack.");
    }
    std::ifstream ifs(manifest_path, std::ios::binary);
    if (!ifs) return fail("Could not open " + manifest_path.string());
    std::ostringstream buf;
    buf << ifs.rdbuf();
    const std::string text = buf.str();
    const std::string_view sv(text);

    std::string glb;
    if (!read_str(sv, "unified_character_glb", glb) || glb.empty()) {
        return fail("Manifest has no \"unified_character_glb\"");
    }

    animator.clear_animation_clips();
    std::string err;
    const i32 imported = animator.import_animations_from_glb(manifest_path.parent_path() / glb, AnimSlot::Count, &err);
    if (imported <= 0) {
        return fail(err.empty() ? ("Could not retarget clips from " + glb) : ("Smart Retarget: " + err));
    }

    struct RoleSlot {
        std::string_view role;
        AnimSlot slot;
    };
    static constexpr RoleSlot kRoles[] = {
        {"idle", AnimSlot::Idle},           {"walk_fwd", AnimSlot::Walk},        {"run_fwd", AnimSlot::Run},
        {"walk_back", AnimSlot::WalkBack},  {"walk_left", AnimSlot::StrafeLeft}, {"walk_right", AnimSlot::StrafeRight},
        {"run_left", AnimSlot::RunLeft},    {"run_right", AnimSlot::RunRight},   {"run_back", AnimSlot::RunBack},
        {"sprint", AnimSlot::Sprint},
        {"turn_l90", AnimSlot::TurnLeft90}, {"turn_r90", AnimSlot::TurnRight90},
        {"turn_left", AnimSlot::TurnLeft180}, {"turn_right", AnimSlot::TurnRight180},
        {"jump", AnimSlot::JumpStart},      {"fall", AnimSlot::Fall},            {"land", AnimSlot::Land},
        {"aim_idle", AnimSlot::AimIdle},    {"aim", AnimSlot::AimIdle},          {"idle_combat", AnimSlot::AimIdle},
        {"attack_light", AnimSlot::Melee},  {"attack_heavy", AnimSlot::Custom0},
        {"block", AnimSlot::Custom1},       {"hit_react", AnimSlot::Custom2},    {"taunt", AnimSlot::Custom3},
    };
    for (AnimSlotBinding& b : animator.slot_bindings()) b.clip_index = -1;
    f32 walk_speed = 0.0f, run_speed = 0.0f;
    int bound = 0;
    usize pos = 0;
    if (find_key(sv, "clips", pos)) {
        std::string_view arr;
        if (extract_block(sv, pos, '[', ']', arr)) {
            usize cur = 1;
            while (cur < arr.size()) {
                const usize ob = arr.find('{', cur);
                if (ob == std::string_view::npos) break;
                std::string_view obj;
                if (!extract_block(arr, ob, '{', '}', obj)) break;
                cur = ob + obj.size();
                std::string name, role;
                read_str(obj, "name", name);
                read_str(obj, "role", role);
                bool loop = true;
                read_bool(obj, "loop", loop);
                f32 spd = 0.0f;
                read_f32(obj, "speed_mps", spd);
                i32 ci = animator.find_clip(name);
                if (ci < 0) {
                    std::string clip_glb;
                    if (read_str(obj, "clip_glb", clip_glb) && !clip_glb.empty()) {
                        const std::filesystem::path cp = manifest_path.parent_path() / clip_glb;
                        std::string ierr;
                        if (std::filesystem::exists(cp)) {
                            (void)animator.import_animations_from_glb(cp, AnimSlot::Count, &ierr);
                            ci = animator.find_clip(name);
                        }
                    }
                }
                if (ci < 0) continue;
                for (const RoleSlot& rs : kRoles) {
                    if (rs.role != role) continue;
                    const bool is_turn = rs.slot == AnimSlot::TurnLeft90 || rs.slot == AnimSlot::TurnRight90 ||
                                         rs.slot == AnimSlot::TurnLeft180 || rs.slot == AnimSlot::TurnRight180;
                    animator.bind_slot(rs.slot, ci, 1.0f, is_turn ? 0.12f : 0.18f);
                    AnimSlotBinding& b = animator.slot_bindings()[static_cast<usize>(rs.slot)];
                    b.loop = loop;
                    b.authored_speed = std::max(0.0f, spd);
                    b.lock_root_xz = true;
                    ++bound;
                    if (rs.slot == AnimSlot::Walk) walk_speed = spd;
                    if (rs.slot == AnimSlot::Run) run_speed = spd;
                    break;
                }
            }
        }
    }
    if (bound == 0) return fail("No clip in the manifest matched after retargeting " + glb);

    movement.walk_speed = 2.25f;
    movement.run_speed = 4.85f;
    movement.sprint_speed = 6.80f;
    movement.crouch_speed = 2.20f;
    movement.aim_speed_multiplier = 1.0f;
    if (walk_speed > 0.1f) animator.set_state_reference_speed("Walk", walk_speed);
    if (run_speed > 0.1f) {
        animator.set_state_reference_speed("Run", run_speed);
        animator.set_state_reference_speed("Sprint", run_speed);
    }
    apply_clip_speeds();

    if (find_key(sv, "recommended_tps_side_camera", pos)) {
        std::string_view blk;
        if (extract_block(sv, pos, '{', '}', blk)) {
            read_f32(blk, "arm_length_m", camera.tps_distance);
            read_f32(blk, "shoulder_offset_x_m", camera.tps_shoulder_x);
            read_f32(blk, "pivot_height_y_m", camera.tps_pivot_height);
            bool orient = true, strafe = true, turn = true;
            read_bool(blk, "orient_character_to_camera_yaw", orient);
            read_bool(blk, "use_strafe_blendspace", strafe);
            read_bool(blk, "use_turn_in_place", turn);
            movement.tps_rotation = orient ? RotationPolicy::StrafeToCamera : RotationPolicy::OrientToMovement;
            animator.directional_locomotion = strafe;
            movement.tps_turn_in_place = turn;
            camera.perspective = CameraPerspective::ThirdPersonRight;
            camera.preferred_tps = CameraPerspective::ThirdPersonRight;
        }
    }

    armed_pack_path.clear();
    weapon_model_path.clear();
    {
        std::string armed;
        if (read_str(sv, "armed_pack", armed) && !armed.empty()) {
            const std::filesystem::path ap = manifest_path.parent_path() /
                std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(armed.data()), armed.size()));
            (void)load_armed_pack(ap);
        }
    }
    {
        std::string wm;
        if (read_str(sv, "weapon_model", wm) && !wm.empty()) {
            std::filesystem::path wp = manifest_path.parent_path() /
                std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(wm.data()), wm.size()));
            std::error_code ec;
            if (!std::filesystem::exists(wp, ec)) {
                const std::filesystem::path alt = manifest_path.parent_path().parent_path() / wm;
                if (std::filesystem::exists(alt, ec)) wp = alt;
                else {
                    const std::filesystem::path alt2 = manifest_path.parent_path().parent_path().parent_path() / wm;
                    if (std::filesystem::exists(alt2, ec)) wp = alt2;
                }
            }
            if (std::filesystem::exists(wp, ec)) {
                weapon_model_path = wp.lexically_normal().generic_string();
            }
        }
    }
    animator.refresh_weapon_sockets();
    animator.build_default_state_machine();
    animator.resolve_sockets();
    return true;
}

bool PawnSystem::ui_text(std::string_view id, std::string& out) const {
    char buf[64];
    auto num = [&](f32 v, bool whole) {
        std::snprintf(buf, sizeof(buf), whole ? "%.0f" : "%.1f", static_cast<double>(v));
        out = buf;
        return true;
    };
    if (id == "pawn.health")     return num(state.health, true);
    if (id == "pawn.max_health") return num(state.max_health, true);
    if (id == "pawn.stamina")    return num(state.stamina, true);
    if (id == "pawn.speed")      return num(state.horizontal_speed, false);
    if (id == "pawn.view") {
        out = is_third_person(camera.perspective) ? "TPS" : "FPS";
        return true;
    }
    if (id.size() > 3 && id.substr(0, 3) == "bp.") {
        const std::string name(id.substr(3));
        if (auto it = blueprint.float_vars().find(name); it != blueprint.float_vars().end()) {
            const f32 v = it->second;
            return num(v, std::abs(v - std::round(v)) < 1e-3f);
        }
        if (auto it = blueprint.bool_vars().find(name); it != blueprint.bool_vars().end()) {
            out = it->second ? "YES" : "NO";
            return true;
        }
        out.clear(); // variable not set yet this play session: show nothing (the html placeholder)
        return true;
    }
    return false;
}

bool PawnSystem::ui_value(std::string_view id, f32& out) const {
    const f32 max_hp = std::max(state.max_health, 1e-3f);
    if (id == "pawn.health01")  { out = std::clamp(state.health / max_hp, 0.0f, 1.0f); return true; }
    if (id == "pawn.stamina01") { out = std::clamp(state.stamina / 100.0f, 0.0f, 1.0f); return true; }
    if (id == "pawn.speed01")   { out = std::clamp(state.normalized_speed, 0.0f, 1.0f); return true; }
    if (id == "pawn.health")    { out = state.health; return true; }
    if (id == "pawn.stamina")   { out = state.stamina; return true; }
    if (id == "pawn.speed")     { out = state.horizontal_speed; return true; }
    if (id.size() > 3 && id.substr(0, 3) == "bp.") {
        const std::string name(id.substr(3));
        if (auto it = blueprint.float_vars().find(name); it != blueprint.float_vars().end()) { out = it->second; return true; }
        if (auto it = blueprint.bool_vars().find(name); it != blueprint.bool_vars().end()) { out = it->second ? 1.0f : 0.0f; return true; }
        out = 0.0f;
        return true;
    }
    return false;
}

bool PawnSystem::reload_blueprint_from_file(const std::filesystem::path& path, std::string* out_error) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        if (out_error) *out_error = "Could not open " + path.string();
        return false;
    }
    std::ostringstream buf;
    buf << ifs.rdbuf();
    const std::string text = buf.str();
    const std::string_view sv(text);
    usize pos = 0;
    std::string_view bp_blk;
    if (!find_key(sv, "blueprint", pos) || !extract_block(sv, pos, '{', '}', bp_blk)) {
        if (out_error) *out_error = "No complete \"blueprint\" section in the file (still being written?)";
        return false;
    }
    PawnBlueprintGraph fresh;
    if (!fresh.from_json(bp_blk)) {
        if (out_error) *out_error = "The blueprint section has no nodes";
        return false;
    }
    fresh.reset_runtime();
    blueprint = std::move(fresh);
    return true;
}

bool PawnSystem::load_pawn_asset(const std::filesystem::path& path, const std::filesystem::path& assets_root,
                                 std::string* out_error) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        if (out_error) *out_error = "Could not open pawn asset file: " + path.string();
        return false;
    }
    std::ostringstream buf;
    buf << ifs.rdbuf();
    const std::string text = buf.str();
    const std::string_view sv(text);

    read_str(sv, "pawn_name", pawn_name);
    asset_path = path.generic_string();

    f32 target_h = 1.78f;
    read_f32(sv, "target_height", target_h);

    // Optional locomotion manifest reference (loads unified GLB + all role bindings in one step!)
    std::string manifest_rel;
    if (read_str(sv, "manifest", manifest_rel) && !manifest_rel.empty()) {
        const auto mfull = resolve_asset_path(manifest_rel, assets_root);
        if (std::filesystem::exists(mfull)) {
            animator.set_target_height(target_h);
            (void)load_locomotion_pack(mfull, out_error);
        }
    }

    std::string char_glb;
    if (read_str(sv, "character_glb", char_glb) && !char_glb.empty()) {
        const auto full = resolve_asset_path(char_glb, assets_root);
        if (std::filesystem::exists(full)) {
            animator.load_character_glb(full, target_h, out_error);
        }
    }

    // Reload external animation GLBs
    usize pos = 0;
    if (find_key(sv, "external_anim_glbs", pos)) {
        std::string_view arr;
        if (extract_block(sv, pos, '[', ']', arr)) {
            usize cur = 1;
            while (cur < arr.size()) {
                const usize q0 = arr.find('"', cur);
                if (q0 == std::string_view::npos) break;
                const usize q1 = arr.find('"', q0 + 1);
                if (q1 == std::string_view::npos) break;
                const std::string rel(arr.substr(q0 + 1, q1 - q0 - 1));
                cur = q1 + 1;
                if (!rel.empty()) {
                    const auto full = resolve_asset_path(rel, assets_root);
                    if (std::filesystem::exists(full)) {
                        animator.import_animations_from_glb(full);
                    }
                }
            }
        }
    }

    // Movement section
    if (find_key(sv, "movement", pos)) {
        std::string_view blk;
        if (extract_block(sv, pos, '{', '}', blk)) {
            read_f32(blk, "walk_speed", movement.walk_speed);
            read_f32(blk, "run_speed", movement.run_speed);
            read_f32(blk, "sprint_speed", movement.sprint_speed);
            read_f32(blk, "crouch_speed", movement.crouch_speed);
            read_f32(blk, "slide_speed", movement.slide_speed);
            read_f32(blk, "jump_height", movement.jump_height);
            read_f32(blk, "gravity", movement.gravity);
            read_f32(blk, "coyote_time", movement.coyote_time);
            read_i32(blk, "max_air_jumps", movement.max_air_jumps);
            i32 rot_i = 0;
            if (read_i32(blk, "tps_rotation", rot_i)) {
                movement.tps_rotation = static_cast<RotationPolicy>(std::clamp(rot_i, 0, 1));
            }
            read_bool(blk, "enable_stamina", movement.enable_stamina);
            read_bool(blk, "turn_in_place", movement.tps_turn_in_place);
            read_f32(blk, "turn_in_place_deg", movement.turn_in_place_threshold_deg);
        }
    }

    // Camera section
    if (find_key(sv, "camera", pos)) {
        std::string_view blk;
        if (extract_block(sv, pos, '{', '}', blk)) {
            i32 pi = 0;
            if (read_i32(blk, "perspective", pi)) {
                camera.perspective = static_cast<CameraPerspective>(
                    std::clamp(pi, 0, static_cast<i32>(CameraPerspective::Count) - 1));
            }
            if (read_i32(blk, "preferred_tps", pi)) {
                camera.preferred_tps = static_cast<CameraPerspective>(
                    std::clamp(pi, 0, static_cast<i32>(CameraPerspective::Count) - 1));
            }
            read_bool(blk, "allow_toggle", camera.allow_perspective_toggle);
            read_f32(blk, "fps_eye_height", camera.fps_eye_height);
            read_f32(blk, "fps_fov_deg", camera.fps_fov_deg);
            read_f32(blk, "ads_fov_deg", camera.ads_fov_deg);
            read_f32(blk, "tps_distance", camera.tps_distance);
            read_f32(blk, "tps_shoulder_x", camera.tps_shoulder_x);
            read_f32(blk, "tps_shoulder_y", camera.tps_shoulder_y);
            read_f32(blk, "tps_fov_deg", camera.tps_fov_deg);
            read_f32(blk, "tps_lag_speed", camera.tps_lag_speed);
            read_f32(blk, "head_bob", camera.head_bob_amplitude);
        }
    }

    // Audio section
    if (find_key(sv, "audio", pos)) {
        std::string_view blk;
        if (extract_block(sv, pos, '{', '}', blk)) {
            read_bool(blk, "enabled", audio.enabled);
            read_f32(blk, "master_volume", audio.master_volume);
            usize cp = 0;
            if (find_key(blk, "cues", cp)) {
                std::string_view arr;
                if (extract_block(blk, cp, '[', ']', arr)) {
                    usize cur = 1;
                    while (cur < arr.size()) {
                        const usize ob = arr.find('{', cur);
                        if (ob == std::string_view::npos) break;
                        std::string_view obj;
                        if (!extract_block(arr, ob, '{', '}', obj)) break;
                        cur = ob + obj.size();
                        i32 ci = -1;
                        if (read_i32(obj, "cue", ci) && ci >= 0 && ci < static_cast<i32>(kPawnAudioCueCount)) {
                            read_f32(obj, "vol", audio.cue_volumes[static_cast<usize>(ci)]);
                            read_str(obj, "wav", audio.wav_paths[static_cast<usize>(ci)]);
                        }
                    }
                }
            }
        }
    }

    // Anim slot bindings
    if (find_key(sv, "anim_slots", pos)) {
        std::string_view arr;
        if (extract_block(sv, pos, '[', ']', arr)) {
            usize cur = 1;
            while (cur < arr.size()) {
                const usize ob = arr.find('{', cur);
                if (ob == std::string_view::npos) break;
                std::string_view obj;
                if (!extract_block(arr, ob, '{', '}', obj)) break;
                cur = ob + obj.size();
                i32 sl = -1, cl = -1;
                if (read_i32(obj, "slot", sl) && read_i32(obj, "clip", cl) &&
                    sl >= 0 && sl < static_cast<i32>(kAnimSlotCount)) {
                    f32 rate = 1.0f, blend = 0.16f;
                    bool loop = true;
                    read_f32(obj, "rate", rate);
                    read_f32(obj, "blend", blend);
                    read_bool(obj, "loop", loop);
                    f32 authored = 0.0f;
                    read_f32(obj, "speed", authored);
                    animator.bind_slot(static_cast<AnimSlot>(sl), cl, rate, blend);
                    animator.slot_bindings()[static_cast<usize>(sl)].loop = loop;
                    animator.slot_bindings()[static_cast<usize>(sl)].authored_speed = std::max(0.0f, authored);
                }
            }
        }
    }

    // Armed set (after the unarmed slots: its clips are appended behind every saved clip index)
    if (manifest_rel.empty()) {
        armed_pack_path.clear();
        weapon_model_path.clear();
    }
    {
        std::string armed_rel;
        if (read_str(sv, "armed_pack", armed_rel) && !armed_rel.empty()) {
            const auto full = resolve_asset_path(armed_rel, assets_root);
            if (std::filesystem::exists(full)) (void)load_armed_pack(full);
        }
    }
    {
        std::string wm_rel;
        if (read_str(sv, "weapon_model", wm_rel) && !wm_rel.empty()) {
            const auto full = resolve_asset_path(wm_rel, assets_root);
            if (std::filesystem::exists(full)) {
                weapon_model_path = full.lexically_normal().generic_string();
            }
        }
    }

    // Foot IK & Clip-Synced Animation Notifies
    {
        bool ik_en = true;
        if (read_bool(sv, "foot_ik_enabled", ik_en)) {
            animator.foot_ik_enabled = ik_en;
        }
        f32 ik_reach = animator.foot_ik_max_reach;
        if (read_f32(sv, "foot_ik_max_reach", ik_reach)) {
            animator.foot_ik_max_reach = std::clamp(ik_reach, 0.05f, 1.0f);
        }
        f32 ik_blend = animator.foot_ik_blend_speed;
        if (read_f32(sv, "foot_ik_blend_speed", ik_blend)) {
            animator.foot_ik_blend_speed = std::clamp(ik_blend, 1.0f, 40.0f);
        }
        f32 ik_fade = animator.foot_ik_lift_fade;
        if (read_f32(sv, "foot_ik_lift_fade", ik_fade)) {
            animator.foot_ik_lift_fade = std::clamp(ik_fade, 0.05f, 0.8f);
        }
        bool jl_en = true;
        animator.joint_limits_enabled = read_bool(sv, "joint_limits_enabled", jl_en) ? jl_en : true;
        f32 jl_str = 1.0f;
        animator.joint_limits_strength =
            read_f32(sv, "joint_limits_strength", jl_str) ? std::clamp(jl_str, 0.0f, 1.0f) : 1.0f;
        f32 as_deg = 12.0f, as_move = 0.35f;
        animator.arm_spread_deg = read_f32(sv, "arm_spread_deg", as_deg) ? std::clamp(as_deg, 0.0f, 35.0f) : 12.0f;
        animator.arm_spread_move = read_f32(sv, "arm_spread_move", as_move) ? std::clamp(as_move, 0.0f, 1.0f) : 0.35f;
        animator.clear_notifies();
        if (find_key(sv, "anim_notifies", pos)) {
            std::string_view arr;
            if (extract_block(sv, pos, '[', ']', arr)) {
                usize cur = 1;
                while (cur < arr.size()) {
                    const usize ob = arr.find('{', cur);
                    if (ob == std::string_view::npos) break;
                    std::string_view obj;
                    if (!extract_block(arr, ob, '{', '}', obj)) break;
                    cur = ob + obj.size();
                    AnimNotify n{};
                    i32 kd = 0;
                    read_str(obj, "clip", n.clip_name);
                    read_f32(obj, "phase", n.phase);
                    if (read_i32(obj, "kind", kd) && kd >= 0 && kd < static_cast<i32>(AnimNotifyKind::Count)) {
                        n.kind = static_cast<AnimNotifyKind>(kd);
                    }
                    read_str(obj, "event", n.event_name);
                    read_str(obj, "param_str", n.param_str);
                    read_f32(obj, "param_float", n.param_float);
                    read_bool(obj, "enabled", n.enabled);
                    if (!n.clip_name.empty() && !n.event_name.empty()) {
                        animator.add_notify(std::move(n));
                    }
                }
            }
        }
        if (find_key(sv, "anim_states", pos)) {
            std::string_view arr;
            if (extract_block(sv, pos, '[', ']', arr)) {
                std::vector<AnimStateNode> loaded_states;
                usize cur = 1;
                while (cur < arr.size()) {
                    const usize ob = arr.find('{', cur);
                    if (ob == std::string_view::npos) break;
                    std::string_view obj;
                    if (!extract_block(arr, ob, '{', '}', obj)) break;
                    cur = ob + obj.size();
                    AnimStateNode s{};
                    i32 sl = 0;
                    read_str(obj, "name", s.name);
                    if (read_i32(obj, "slot", sl) && sl >= 0 && sl < static_cast<i32>(kAnimSlotCount)) {
                        s.slot = static_cast<AnimSlot>(sl);
                    }
                    read_f32(obj, "x", s.graph_pos.x);
                    read_f32(obj, "y", s.graph_pos.y);
                    read_f32(obj, "rate", s.speed_scale);
                    read_bool(obj, "scale_v", s.scale_by_velocity);
                    read_f32(obj, "ref_speed", s.reference_speed);
                    read_bool(obj, "loop", s.loop);
                    read_bool(obj, "steps", s.emit_footsteps);
                    if (!s.name.empty()) loaded_states.push_back(std::move(s));
                }
                if (!loaded_states.empty()) {
                    animator.states() = std::move(loaded_states);
                    animator.transitions().clear();
                    if (find_key(sv, "anim_transitions", pos)) {
                        std::string_view tarr;
                        if (extract_block(sv, pos, '[', ']', tarr)) {
                            usize tcur = 1;
                            while (tcur < tarr.size()) {
                                const usize ob = tarr.find('{', tcur);
                                if (ob == std::string_view::npos) break;
                                std::string_view obj;
                                if (!extract_block(tarr, ob, '{', '}', obj)) break;
                                tcur = ob + obj.size();
                                AnimTransitionRule r{};
                                i32 cd = 0;
                                read_i32(obj, "from", r.from_state);
                                read_i32(obj, "to", r.to_state);
                                if (read_i32(obj, "cond", cd) && cd >= 0 && cd < static_cast<i32>(AnimConditionKind::Count)) {
                                    r.condition = static_cast<AnimConditionKind>(cd);
                                }
                                read_f32(obj, "thresh", r.threshold);
                                read_bool(obj, "neg", r.negate);
                                read_f32(obj, "blend", r.blend_duration);
                                read_i32(obj, "prio", r.priority);
                                (void)animator.add_transition(r);
                            }
                        }
                    }
                }
            }
        }
    }

    // Blueprint section
    if (find_key(sv, "blueprint", pos)) {
        std::string_view bp_blk;
        if (extract_block(sv, pos, '{', '}', bp_blk)) {
            blueprint.from_json(bp_blk);
        }
    }

    return true;
}

bool PawnSystem::load_armed_pack(const std::filesystem::path& manifest_path, std::string* out_error) {
    auto fail = [&](std::string msg) {
        if (out_error) *out_error = std::move(msg);
        return false;
    };
    if (!animator.has_character()) return fail("Load a character first");
    std::ifstream ifs(manifest_path, std::ios::binary);
    if (!ifs) return fail("Could not open " + manifest_path.generic_string());
    std::ostringstream buf;
    buf << ifs.rdbuf();
    const std::string text = buf.str();
    const std::string_view sv(text);
    const std::filesystem::path dir = manifest_path.parent_path();

    struct RoleSlot {
        std::string_view role;
        AnimSlot slot;
    };
    static constexpr RoleSlot kRoles[] = {
        {"idle", AnimSlot::Idle},           {"walk_fwd", AnimSlot::Walk},          {"run_fwd", AnimSlot::Run},
        {"walk_back", AnimSlot::WalkBack},  {"run_back", AnimSlot::RunBack},       {"walk_left", AnimSlot::StrafeLeft},
        {"walk_right", AnimSlot::StrafeRight}, {"run_left", AnimSlot::RunLeft},    {"run_right", AnimSlot::RunRight},
        {"sprint", AnimSlot::Sprint},       {"jump", AnimSlot::JumpStart},         {"fall", AnimSlot::Fall},
        {"land", AnimSlot::Land},           {"crouch_idle", AnimSlot::CrouchIdle}, {"crouch_walk", AnimSlot::CrouchWalk},
        {"aim_idle", AnimSlot::AimIdle},    {"aim_walk", AnimSlot::AimWalk},       {"shoot", AnimSlot::Shoot},
        {"reload", AnimSlot::Reload},       {"custom0", AnimSlot::Custom0},        {"custom1", AnimSlot::Custom1},
        {"custom2", AnimSlot::Custom2},     {"custom3", AnimSlot::Custom3},
    };

    const bool was_armed = animator.is_armed();
    if (was_armed) set_armed(false);
    animator.clear_armed_set();
    armed_walk_speed = 0.0f;
    armed_run_speed = 0.0f;
    std::string first_error;
    int bound = 0;
    usize pos = 0;
    if (find_key(sv, "clips", pos)) {
        std::string_view arr;
        if (extract_block(sv, pos, '[', ']', arr)) {
            usize cur = 1;
            while (cur < arr.size()) {
                const usize ob = arr.find('{', cur);
                if (ob == std::string_view::npos) break;
                std::string_view obj;
                if (!extract_block(arr, ob, '{', '}', obj)) break;
                cur = ob + obj.size();
                std::string role, file;
                read_str(obj, "role", role);
                read_str(obj, "source_fbx", file);
                if (file.empty()) read_str(obj, "file", file);
                bool loop = true;
                read_bool(obj, "loop", loop);
                f32 spd = 0.0f;
                read_f32(obj, "speed_mps", spd);
                AnimSlot slot = AnimSlot::Count;
                for (const RoleSlot& rs : kRoles) {
                    if (rs.role == role) slot = rs.slot;
                }
                if (slot == AnimSlot::Count || file.empty()) continue;
                std::string err;
                const std::filesystem::path p =
                    dir / std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(file.data()), file.size()));
                if (animator.import_armed_clip(p, slot, spd, loop, &err) < 0) {
                    if (first_error.empty()) first_error = file + ": " + (err.empty() ? "no clip" : err);
                    continue;
                }
                ++bound;
                if (slot == AnimSlot::Walk) armed_walk_speed = spd;
                if (slot == AnimSlot::Run) armed_run_speed = spd;
            }
        }
    }
    if (!animator.has_armed_set()) {
        return fail(bound == 0 ? ("No armed clip loaded" + (first_error.empty() ? std::string() : " (" + first_error + ")"))
                               : std::string("The armed pack has no \"idle\" clip"));
    }
    std::string weapon;
    weapon_model_path.clear();
    if (read_str(sv, "weapon_model", weapon) && !weapon.empty()) {
        const std::filesystem::path wp =
            dir / std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(weapon.data()), weapon.size()));
        std::error_code ec;
        if (std::filesystem::exists(wp, ec)) weapon_model_path = wp.generic_string();
    }
    armed_pack_path = manifest_path.generic_string();
    animator.refresh_weapon_sockets();
    if (was_armed) set_armed(true);
    return true;
}

void PawnSystem::set_armed(bool armed) {
    animator.set_armed(armed);
    sync_armed_movement();
}

void PawnSystem::sync_armed_movement() {
    const bool armed = animator.is_armed();
    if (armed == armed_speeds_applied_) return;
    apply_clip_speeds();
    armed_speeds_applied_ = armed;
    state.is_armed = armed;
}

HumanoidBone PawnSystem::apply_hit(const Vec3& world_point, const Vec3& world_dir, f32 strength) {
    // World -> draw space (the pawn is drawn at feet_pos, rotated by pi/2 - body_yaw about +Y)
    const f32 rot = std::atan2(std::cos(state.body_yaw), std::sin(state.body_yaw));
    const f32 c = std::cos(-rot), s = std::sin(-rot);
    auto to_m = [&](const Vec3& v) { return Vec3{c * v.x + s * v.z, v.y, -s * v.x + c * v.z}; };
    const HumanoidBone b = animator.apply_hit_reaction(to_m(world_point - state.feet_pos), to_m(world_dir), strength);
    // Stagger: torso / hips / leg hits shove the body a little along the shot (feet slide a step)
    if (b == HumanoidBone::Hips || b == HumanoidBone::Spine || b == HumanoidBone::Spine1 ||
        b == HumanoidBone::Spine2 || b == HumanoidBone::LeftUpperLeg || b == HumanoidBone::RightUpperLeg) {
        const Vec3 push{world_dir.x, 0.0f, world_dir.z};
        const f32 len = std::sqrt(push.x * push.x + push.z * push.z);
        if (len > 1e-4f) {
            const f32 k = std::min(0.55f * strength, 3.0f) / len;
            state.velocity.x += push.x * k;
            state.velocity.z += push.z * k;
        }
    }
    state.shake_trauma = std::min(1.0f, state.shake_trauma + 0.12f * strength);
    return b;
}

bool PawnSystem::save_pose_file(std::string* out_error) const {
    if (pose_file_path.empty()) {
        if (out_error) *out_error = "no pack loaded (pose file path unknown)";
        return false;
    }
    const std::string& p = pose_file_path;
    if (!animator.save_pose_corrections(std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(p.data()), p.size())))) {
        if (out_error) *out_error = "could not write " + p;
        return false;
    }
    return true;
}

bool PawnSystem::load_pose_file(std::string* out_error) {
    if (pose_file_path.empty()) {
        if (out_error) *out_error = "no pack loaded (pose file path unknown)";
        return false;
    }
    const std::string& p = pose_file_path;
    return animator.load_pose_corrections(std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(p.data()), p.size())), out_error);
}

void PawnSystem::apply_clip_speeds() {
    const auto& sl = animator.slot_bindings();
    auto spd = [&](AnimSlot s) { return sl[static_cast<usize>(s)].clip_index >= 0 ? sl[static_cast<usize>(s)].authored_speed : 0.0f; };
    auto avg2 = [](f32 a, f32 b) { return (a > 0.1f && b > 0.1f) ? 0.5f * (a + b) : std::max(a, b); };
    const f32 walk = spd(AnimSlot::Walk);
    const f32 run = spd(AnimSlot::Run);
    if (walk > 0.1f) movement.walk_speed = walk;
    if (run > 0.1f) movement.run_speed = run;
    const f32 walk_side = avg2(spd(AnimSlot::StrafeLeft), spd(AnimSlot::StrafeRight));
    f32 run_side = avg2(spd(AnimSlot::RunLeft), spd(AnimSlot::RunRight));
    if (run_side <= 0.1f) run_side = walk_side; // no run-strafe clips: the strafe clip plays when running sideways
    const f32 walk_back = spd(AnimSlot::WalkBack);
    f32 run_back = spd(AnimSlot::RunBack);
    if (run_back <= 0.1f) run_back = walk_back;
    // No backwards clip: the forward clip plays in reverse -> same speed as forward.
    movement.walk_strafe_speed = walk_side;
    movement.run_strafe_speed = run_side;
    movement.walk_back_speed = walk_back > 0.1f ? walk_back : movement.walk_speed;
    movement.run_back_speed = run_back > 0.1f ? run_back : movement.run_speed;
    movement.sprint_speed = std::max(movement.sprint_speed, movement.run_speed * 1.25f);
}

} // namespace nova::gameplay
