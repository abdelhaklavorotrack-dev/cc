    // =========================================================================
    // NOVA STUDIO 1.0 — PHASE I.3: MULTI-CAMERA & CUTSCENE SEQUENCER TIMELINE
    // Window ID 17 (Dockable Chrome Tab / Split View / Isolate / Floating)
    //   - 4 Synchronized Tracks: Camera Shots (with smooth blends), Animation,
    //     Audio (.wav), and Gameplay Events / VFX (.nova.fx.json) / Subtitles
    //   - Saves & loads .nova.cutscene.json in assets/cutscenes/
    //   - Drives live multi-camera cuts & blends in both Editor & Play modes
    // =========================================================================

    struct CutsceneSequencerState {
        gameplay::actor::CutsceneAsset asset{};
        std::filesystem::path file_path{};
        std::string rel_path{};
        bool dirty = false;

        bool playing = false;
        f32 playhead_sec = 0.0f;
        bool scrubbing = false;

        int sel_track = 0; // 0=Camera, 1=Anim, 2=Audio, 3=Event
        int sel_idx = -1;

        std::string active_subtitle{};
        f32 subtitle_left = 0.0f;

        // Live evaluated camera override (read by frame_input_play.inl!)
        bool cam_override_active = false;
        Vec3 cam_pos{0.0f, 2.0f, 6.0f};
        Vec3 cam_target{0.0f, 2.0f, 5.0f};
        f32 cam_fov_y = 0.90f;
    };

    CutsceneSequencerState cutscene_{};

    [[nodiscard]] bool cutscene_camera_override_active() const noexcept {
        return cutscene_.cam_override_active;
    }

    void apply_cutscene_camera_override(renderer::Camera& out_cam) const noexcept {
        if (!cutscene_.cam_override_active) return;
        out_cam.position = cutscene_.cam_pos;
        out_cam.target = cutscene_.cam_target;
        out_cam.fov_y = cutscene_.cam_fov_y;
    }

    void open_cutscene_sequencer(bool dock_split = true) {
        win_cutscene_sequencer_.open = true;
        win_cutscene_sequencer_.minimized = false;
        win_cutscene_sequencer_.z_order = ++floating_z_counter_;
        if (dock_split) {
            dock_window_as_tab(17, true);
        }
    }

    void open_cutscene_file(const std::filesystem::path& abs_path) {
        gameplay::actor::CutsceneAsset loaded{};
        std::string err;
        if (!gameplay::actor::load_cutscene_asset(abs_path, loaded, &err)) {
            toast("Could not load cutscene: " + err);
            return;
        }
        cutscene_.asset = std::move(loaded);
        cutscene_.file_path = abs_path;
        std::error_code ec;
        const auto rel = std::filesystem::relative(abs_path, asset_vfs_.root(), ec);
        cutscene_.rel_path = (!ec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0)
                                 ? rel.generic_string() : abs_path.generic_string();
        cutscene_.dirty = false;
        cutscene_.playing = false;
        cutscene_.playhead_sec = 0.0f;
        cutscene_.sel_idx = -1;
        open_cutscene_sequencer(dock_split_mode_);
        toast("Opened Cutscene -> " + abs_path.filename().string());
    }

    void stop_cutscene_playback() {
        cutscene_.playing = false;
        cutscene_.playhead_sec = 0.0f;
        cutscene_.cam_override_active = false;
        cutscene_.active_subtitle.clear();
        cutscene_.subtitle_left = 0.0f;
    }

    void resolve_cutscene_shot_pose(const gameplay::actor::CutsceneCameraShot& s,
                                    Vec3& out_pos, Vec3& out_fwd, f32& out_fov_y) const noexcept {
        for (const auto& e : entities) {
            if (e.kind == EntityKind::CineCamera && !s.camera_name.empty() && e.name == s.camera_name) {
                out_pos = e.position;
                out_fwd = math::normalize(e.forward_dir());
                const f32 fl = (s.focal_mm > 1.0f) ? s.focal_mm : e.camera->focal_mm;
                out_fov_y = renderer::vertical_fov_from_focal(fl, e.camera->sensor);
                return;
            }
        }
        out_pos = s.fallback_pos;
        const f32 p = math::radians(s.fallback_rot_deg.x);
        const f32 y = math::radians(s.fallback_rot_deg.y);
        out_fwd = math::normalize(Vec3{-std::sin(y) * std::cos(p), std::sin(p), -std::cos(y) * std::cos(p)});
        out_fov_y = 2.0f * std::atan(12.0f / std::clamp(s.focal_mm, 14.0f, 250.0f)); // 35mm full-frame vertical FOV
    }

    void step_cutscene_sequencer(f32 dt, const renderer::Camera& cam) {
        if (cutscene_.subtitle_left > 0.0f) {
            cutscene_.subtitle_left -= dt;
            if (cutscene_.subtitle_left <= 0.0f) {
                cutscene_.subtitle_left = 0.0f;
                cutscene_.active_subtitle.clear();
            }
        }

        const auto& cs = cutscene_.asset;
        const f32 dur = std::max(0.5f, cs.duration_sec);
        const f32 prev_t = cutscene_.playhead_sec;
        const bool was_playing = cutscene_.playing;

        if (cutscene_.playing) {
            cutscene_.playhead_sec += dt;
            if (cutscene_.playhead_sec >= dur) {
                if (cs.loop) {
                    cutscene_.playhead_sec = std::fmod(cutscene_.playhead_sec, dur);
                } else {
                    cutscene_.playhead_sec = dur;
                    cutscene_.playing = false;
                }
            }
        }

        const f32 t = cutscene_.playhead_sec;
        // Fire cues crossed during playback
        if (was_playing && t > prev_t) {
            auto crossed = [&](f32 cue_t) -> bool {
                return (cue_t >= prev_t && cue_t < t) || (prev_t == 0.0f && cue_t == 0.0f);
            };
            for (const auto& ac : cs.anim_cues) {
                if (!crossed(ac.time_sec)) continue;
                if (!ac.clip_or_state.empty()) {
                    pawn_sys_.animator.transition_to_state(ac.clip_or_state);
                }
            }
            for (const auto& au : cs.audio_cues) {
                if (!crossed(au.time_sec) || au.audio_path.empty()) continue;
                std::filesystem::path p(au.audio_path);
                if (!p.is_absolute()) p = asset_vfs_.root() / p;
                audition_audio_file(p);
            }
            for (const auto& ev : cs.event_cues) {
                if (!crossed(ev.time_sec)) continue;
                if (!ev.signal_tag.empty()) {
                    (void)actor_runtime_.broadcast(gameplay::actor::ActorEvent::OnSignal,
                                                   ev.signal_tag, ev.value, cam.target, 0u);
                }
                if (!ev.fx_spec.empty()) {
                    (void)emit_vfx_by_name_or_path(ev.fx_spec, cam.target, std::max(0.25f, ev.value));
                }
                if (!ev.subtitle.empty()) {
                    cutscene_.active_subtitle = loc_studio_.table.resolve(ev.subtitle);
                    cutscene_.subtitle_left = std::max(0.5f, ev.subtitle_dur);
                }
            }
        }

        // Evaluate Camera Track (active while Playing OR while scrubbing with shots present)
        cutscene_.cam_override_active = false;
        if ((cutscene_.playing || cutscene_.scrubbing) && !cs.camera_shots.empty()) {
            int active_i = -1;
            int prev_i = -1;
            for (int i = 0; i < static_cast<int>(cs.camera_shots.size()); ++i) {
                const auto& s = cs.camera_shots[static_cast<usize>(i)];
                if (t >= s.start_sec && t <= s.start_sec + s.duration_sec) {
                    active_i = i;
                } else if (s.start_sec < t) {
                    if (prev_i < 0 || s.start_sec > cs.camera_shots[static_cast<usize>(prev_i)].start_sec) {
                        prev_i = i;
                    }
                }
            }
            if (active_i >= 0) {
                const auto& cur = cs.camera_shots[static_cast<usize>(active_i)];
                Vec3 p1{}, f1{};
                f32 fov1 = 0.90f;
                resolve_cutscene_shot_pose(cur, p1, f1, fov1);

                const f32 elapsed_in_shot = t - cur.start_sec;
                if (prev_i >= 0 && cur.blend_sec > 0.01f && elapsed_in_shot < cur.blend_sec) {
                    Vec3 p0{}, f0{};
                    f32 fov0 = 0.90f;
                    resolve_cutscene_shot_pose(cs.camera_shots[static_cast<usize>(prev_i)], p0, f0, fov0);
                    const f32 u = std::clamp(elapsed_in_shot / cur.blend_sec, 0.0f, 1.0f);
                    const f32 k = u * u * (3.0f - 2.0f * u); // cubic smoothstep
                    cutscene_.cam_pos = p0 + (p1 - p0) * k;
                    const Vec3 fwd = math::normalize(f0 + (f1 - f0) * k);
                    cutscene_.cam_target = cutscene_.cam_pos + fwd;
                    cutscene_.cam_fov_y = fov0 + (fov1 - fov0) * k;
                } else {
                    cutscene_.cam_pos = p1;
                    cutscene_.cam_target = p1 + f1;
                    cutscene_.cam_fov_y = fov1;
                }
                cutscene_.cam_override_active = true;
            }
        }
    }

    // Draws 2.39:1 cinematic letterbox bars and active subtitle over the 3D viewport during Cutscene playback!
    void draw_cutscene_viewport_overlay(renderer::UiOverlay& ui, f32 vx, f32 vy, f32 vw, f32 vh, f32 sc) const {
        if (vw < 64.0f || vh < 64.0f) return;
        const bool show_bars = cutscene_.playing && cutscene_.asset.letterbox;
        const bool show_sub = !cutscene_.active_subtitle.empty();
        if (!show_bars && !show_sub) return;

        const f32 bar_h = show_bars ? std::clamp(vh * 0.105f, 18.0f * sc, 96.0f * sc) : 0.0f;
        if (show_bars) {
            ui.rect(vx, vy, vw, bar_h, {0.01f, 0.01f, 0.015f, 0.96f});
            ui.rect(vx, vy + vh - bar_h, vw, bar_h, {0.01f, 0.01f, 0.015f, 0.96f});
        }
        if (show_sub) {
            const f32 sfs = 15.0f * sc;
            const std::string fit = renderer::ui_fit_label(ui, cutscene_.active_subtitle, sfs, vw - 48.0f * sc);
            const f32 tw = ui.measure_text(fit, sfs);
            const f32 pad_x = 16.0f * sc;
            const f32 box_w = tw + pad_x * 2.0f;
            const f32 box_h = 30.0f * sc;
            const f32 bx = vx + (vw - box_w) * 0.5f;
            const f32 by = vy + vh - std::max(bar_h, 16.0f * sc) - box_h - 10.0f * sc;
            ui.rect_rounded(bx, by, box_w, box_h, 6.0f * sc, {0.02f, 0.03f, 0.05f, 0.84f},
                            {0.85f, 0.88f, 0.96f, 0.25f}, 1.0f * sc);
            ui.text(bx + pad_x, by + (box_h - sfs) * 0.5f, fit, sfs, {0.98f, 0.98f, 1.0f, 1.0f});
        }
    }

    void draw_cutscene_sequencer_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui,
                                        renderer::WorldRenderer& world, const platform::Input& input,
                                        const renderer::Camera& cam, f32 sc, bool focused, bool lmb_dbl) {
        using namespace gameplay::actor;
        const auto& theme = renderer::kNovaStudioTheme;
        const Vec4 col_bg = theme.well;
        const Vec4 col_card = theme.card;
        const Vec4 col_border = theme.border;
        const Vec4 col_text = theme.text;
        const Vec4 col_muted = theme.muted_text;
        const Vec4 col_accent = theme.accent;
        const Vec4 col_green = theme.positive;
        const Vec4 col_amber = theme.warning;
        const Vec4 col_danger = theme.danger;
        const Vec4 col_cam = theme.domain_camera;
        const Vec4 col_cyan = Vec4{0.20f, 0.88f, 0.96f, 1.0f};

        const std::string title = std::format("NOVA Cutscene Sequencer  —  {}{}",
                                              cutscene_.asset.name, cutscene_.dirty ? " *" : "");
        if (!uictx.begin_floating_window(win_cutscene_sequencer_, title, renderer::UiIcon::Camera, col_cam,
                                         floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }

        CutsceneAsset& cs = cutscene_.asset;
        const f32 cx = uictx.x;
        const f32 cw = uictx.w;
        bool changed = false;

        // ---- 1. Transport + Name + Save/Load Bar ----
        {
            const f32 bh = 25.0f * sc;
            f32 x = cx;
            if (uictx.button_at(x, uictx.y, 32.0f * sc, bh, "|<", false, col_muted, 10.5f, "Rewind to 0.0s")) {
                cutscene_.playhead_sec = 0.0f;
                cutscene_.active_subtitle.clear();
            }
            x += 36.0f * sc;
            if (uictx.button_at(x, uictx.y, 68.0f * sc, bh, cutscene_.playing ? "|| Pause" : "> Play",
                                cutscene_.playing, col_green, 10.2f)) {
                if (!cutscene_.playing && cutscene_.playhead_sec >= cs.duration_sec - 0.05f) cutscene_.playhead_sec = 0.0f;
                cutscene_.playing = !cutscene_.playing;
            }
            x += 72.0f * sc;
            if (uictx.button_at(x, uictx.y, 48.0f * sc, bh, "Stop", false, col_danger, 10.0f)) {
                stop_cutscene_playback();
            }
            x += 52.0f * sc;
            if (uictx.button_at(x, uictx.y, 48.0f * sc, bh, "Loop", cs.loop, col_amber, 9.8f)) {
                cs.loop = !cs.loop;
                changed = true;
            }
            x += 52.0f * sc;
            if (uictx.button_at(x, uictx.y, 52.0f * sc, bh, "2.39:1", cs.letterbox, col_cam, 9.6f, "Cinematic Letterbox Bars")) {
                cs.letterbox = !cs.letterbox;
                changed = true;
            }
            x += 56.0f * sc;

            const std::string tc = std::format("{:05.2f}s / {:.1f}s", cutscene_.playhead_sec, cs.duration_sec);
            const f32 tcw = ui.measure_text(tc, 10.6f * sc) + 12.0f * sc;
            ui.text(x + 4.0f * sc, uictx.text_y(uictx.y, bh, 10.6f * sc), tc, 10.6f * sc, col_text);
            x += tcw + 4.0f * sc;

            const f32 save_w = 78.0f * sc;
            const f32 name_w = std::max(60.0f * sc, (cx + cw - save_w - 6.0f * sc) - x);
            if (name_w > 64.0f * sc) {
                changed |= uictx.text_input_box(9750u, x, uictx.y, name_w, bh, cs.name, "Cutscene name",
                                                input, focused_text_id, false, nullptr, ui_time_sec_);
            }
            if (uictx.button_at(cx + cw - save_w, uictx.y, save_w, bh, "Save .cs", cutscene_.dirty, col_cam, 10.0f,
                                "Save as assets/cutscenes/<name>.nova.cutscene.json")) {
                std::string fname = cs.name.empty() ? "cutscene" : cs.name;
                for (char& ch : fname) {
                    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                                    (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
                    if (!ok) ch = '_';
                }
                const auto save_p = !cutscene_.file_path.empty()
                    ? cutscene_.file_path
                    : (asset_vfs_.root() / "cutscenes" / (fname + ".nova.cutscene.json"));
                std::string err;
                if (save_cutscene_asset(save_p, cs, &err)) {
                    cutscene_.file_path = save_p;
                    cutscene_.dirty = false;
                    asset_vfs_.request_rescan();
                    toast("Saved Cutscene -> " + save_p.filename().string());
                } else {
                    toast("Save cutscene failed: " + err);
                }
            }
            uictx.y += bh + 6.0f * sc;
        }

        // ---- 2. Quick-Add Track Cues Row + Duration Slider ----
        {
            const f32 bh = 22.0f * sc;
            const f32 bw4 = (cw - 12.0f * sc) * 0.25f;
            if (uictx.button_at(cx, uictx.y, bw4, bh, "+ Cam Shot", false, col_cam, 9.8f,
                                "Capture selected CineCamera (or spawn one at current view) as a shot at playhead")) {
                std::string cname;
                Vec3 fpos = cam.position;
                const Vec3 fwd = math::normalize(cam.target - cam.position);
                Vec3 frot{math::degrees(std::asin(std::clamp(fwd.y, -0.98f, 0.98f))),
                          math::degrees(std::atan2(-fwd.x, -fwd.z)), 0.0f};
                f32 fmm = 35.0f;
                if (selected >= 0 && selected < static_cast<int>(entities.size()) &&
                    entities[static_cast<usize>(selected)].kind == EntityKind::CineCamera) {
                    const auto& ce = entities[static_cast<usize>(selected)];
                    cname = ce.name; fpos = ce.position; frot = ce.rotation_deg; fmm = ce.camera->focal_mm;
                } else {
                    const int ci = spawn_cine_camera(world, fpos, frot);
                    cname = entities[static_cast<usize>(ci)].name;
                }
                f32 st = cutscene_.playhead_sec;
                if (!cs.camera_shots.empty() && st == 0.0f) {
                    const auto& last = cs.camera_shots.back();
                    st = std::min(cs.duration_sec - 0.5f, last.start_sec + last.duration_sec);
                }
                cs.camera_shots.push_back(CutsceneCameraShot{cname, std::max(0.0f, st), 3.0f, 0.6f, fmm, fpos, frot});
                cutscene_.sel_track = 0;
                cutscene_.sel_idx = static_cast<int>(cs.camera_shots.size()) - 1;
                changed = true;
            }
            if (uictx.button_at(cx + bw4 + 4.0f * sc, uictx.y, bw4, bh, "+ Anim Cue", false, col_cyan, 9.8f)) {
                cs.anim_cues.push_back(CutsceneAnimCue{cutscene_.playhead_sec, "Player", "Idle"});
                cutscene_.sel_track = 1;
                cutscene_.sel_idx = static_cast<int>(cs.anim_cues.size()) - 1;
                changed = true;
            }
            if (uictx.button_at(cx + (bw4 + 4.0f * sc) * 2.0f, uictx.y, bw4, bh, "+ Audio Cue", false, col_amber, 9.8f)) {
                const std::string ap = cb_selected_rel_.ends_with(".wav") ? cb_selected_rel_ : std::string{};
                cs.audio_cues.push_back(CutsceneAudioCue{cutscene_.playhead_sec, ap, 1.0f});
                cutscene_.sel_track = 2;
                cutscene_.sel_idx = static_cast<int>(cs.audio_cues.size()) - 1;
                changed = true;
            }
            if (uictx.button_at(cx + (bw4 + 4.0f * sc) * 3.0f, uictx.y, bw4, bh, "+ Event / Sub", false, col_green, 9.8f)) {
                cs.event_cues.push_back(CutsceneEventCue{cutscene_.playhead_sec, "cutscene_event", "", 1.0f, "Subtitle text...", 2.5f});
                cutscene_.sel_track = 3;
                cutscene_.sel_idx = static_cast<int>(cs.event_cues.size()) - 1;
                changed = true;
            }
            uictx.y += bh + 6.0f * sc;
        }
        changed |= uictx.property_slider(9751u, "Sequence Duration", cs.duration_sec, 1.0f, 120.0f, col_cam, "%.1f s");

        // ---- 3. Interactive 4-Track Visual Timeline Canvas ----
        {
            const f32 lbl_w = 88.0f * sc;
            const f32 ruler_h = 20.0f * sc;
            const f32 trk_h = 28.0f * sc;
            const f32 tl_h = ruler_h + trk_h * 4.0f + 4.0f * sc;
            const f32 tl_x = cx;
            const f32 tl_y = uictx.y;
            const f32 track_x = tl_x + lbl_w;
            const f32 track_w = std::max(80.0f * sc, cw - lbl_w - 4.0f * sc);
            const f32 dur = std::max(0.5f, cs.duration_sec);

            ui.rect_rounded(tl_x, tl_y, cw, tl_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);

            // Scrubbing on ruler or tracks
            const bool over_ruler = !uictx.blocked && uictx.mx >= track_x && uictx.mx <= track_x + track_w &&
                                    uictx.my >= tl_y && uictx.my <= tl_y + ruler_h;
            if (over_ruler && uictx.lmb_press) cutscene_.scrubbing = true;
            if (!uictx.lmb_down) cutscene_.scrubbing = false;
            if (cutscene_.scrubbing) {
                const f32 u = std::clamp((uictx.mx - track_x) / track_w, 0.0f, 1.0f);
                cutscene_.playhead_sec = u * dur;
            }

            // Ruler ticks
            ui.rect(tl_x + 1.0f * sc, tl_y + ruler_h, cw - 2.0f * sc, 1.0f * sc, col_border);
            ui.text(tl_x + 8.0f * sc, tl_y + 4.0f * sc, "TIMELINE", 9.2f * sc, col_muted);
            const int ticks = std::clamp(static_cast<int>(dur), 2, 12);
            for (int i = 0; i <= ticks; ++i) {
                const f32 f = static_cast<f32>(i) / static_cast<f32>(ticks);
                const f32 tx = track_x + f * track_w;
                ui.line(tx, tl_y + ruler_h - 6.0f * sc, tx, tl_y + tl_h - 2.0f * sc, 1.0f * sc, renderer::ui_alpha(col_border, 0.55f));
                if (i < ticks) {
                    ui.text(tx + 3.0f * sc, tl_y + 3.0f * sc, std::format("{:.1f}s", f * dur), 8.6f * sc, col_muted);
                }
            }

            const char* tnames[4] = {"CAMERA", "ANIM", "AUDIO", "EVENTS"};
            const Vec4 tcols[4] = {col_cam, col_cyan, col_amber, col_green};
            for (int tr = 0; tr < 4; ++tr) {
                const f32 ry = tl_y + ruler_h + static_cast<f32>(tr) * trk_h;
                ui.rect(tl_x + 1.0f * sc, ry + trk_h, cw - 2.0f * sc, 1.0f * sc, renderer::ui_alpha(col_border, 0.6f));
                ui.text(tl_x + 8.0f * sc, ry + (trk_h - 9.8f * sc) * 0.5f, tnames[tr], 9.8f * sc, tcols[tr]);
                ui.line(track_x, ry, track_x, ry + trk_h, 1.0f * sc, col_border);
            }

            auto x_at = [&](f32 sec) -> f32 {
                return track_x + std::clamp(sec / dur, 0.0f, 1.0f) * track_w;
            };

            // Track 0: Camera Shots
            const f32 y0 = tl_y + ruler_h + 3.0f * sc;
            for (int i = 0; i < static_cast<int>(cs.camera_shots.size()); ++i) {
                const auto& s = cs.camera_shots[static_cast<usize>(i)];
                const f32 sx0 = x_at(s.start_sec);
                const f32 sx1 = x_at(s.start_sec + s.duration_sec);
                const f32 sw = std::max(18.0f * sc, sx1 - sx0);
                const bool sel = (cutscene_.sel_track == 0 && cutscene_.sel_idx == i);
                ui.rect_rounded(sx0, y0, sw, trk_h - 6.0f * sc, 4.0f * sc,
                                renderer::ui_tint(col_card, col_cam, sel ? 0.45f : 0.25f),
                                sel ? col_text : col_cam, 1.0f * sc);
                ui.text(sx0 + 4.0f * sc, y0 + 5.0f * sc,
                        renderer::ui_fit_label(ui, s.camera_name.empty() ? "Cam" : s.camera_name, 9.0f * sc, sw - 8.0f * sc),
                        9.0f * sc, col_text);
                if (!uictx.blocked && uictx.lmb_press && uictx.mx >= sx0 && uictx.mx <= sx0 + sw &&
                    uictx.my >= y0 && uictx.my <= y0 + trk_h - 6.0f * sc) {
                    cutscene_.sel_track = 0; cutscene_.sel_idx = i;
                }
            }

            // Track 1..3 markers helper
            auto draw_marker = [&](int tr, int idx, f32 sec, std::string_view lbl) {
                const f32 mxp = x_at(sec);
                const f32 myp = tl_y + ruler_h + static_cast<f32>(tr) * trk_h + 4.0f * sc;
                const f32 mw = std::min(96.0f * sc, std::max(28.0f * sc, ui.measure_text(lbl, 8.8f * sc) + 12.0f * sc));
                const bool sel = (cutscene_.sel_track == tr && cutscene_.sel_idx == idx);
                ui.rect_rounded(mxp, myp, mw, trk_h - 8.0f * sc, 4.0f * sc,
                                renderer::ui_tint(col_card, tcols[tr], sel ? 0.48f : 0.24f),
                                sel ? col_text : tcols[tr], 1.0f * sc);
                ui.text(mxp + 5.0f * sc, myp + 4.0f * sc, renderer::ui_fit_label(ui, lbl, 8.8f * sc, mw - 8.0f * sc), 8.8f * sc, col_text);
                if (!uictx.blocked && uictx.lmb_press && uictx.mx >= mxp && uictx.mx <= mxp + mw &&
                    uictx.my >= myp && uictx.my <= myp + trk_h - 8.0f * sc) {
                    cutscene_.sel_track = tr; cutscene_.sel_idx = idx;
                }
            };
            for (int i = 0; i < static_cast<int>(cs.anim_cues.size()); ++i)
                draw_marker(1, i, cs.anim_cues[static_cast<usize>(i)].time_sec, cs.anim_cues[static_cast<usize>(i)].clip_or_state);
            for (int i = 0; i < static_cast<int>(cs.audio_cues.size()); ++i) {
                const auto& au = cs.audio_cues[static_cast<usize>(i)];
                draw_marker(2, i, au.time_sec, au.audio_path.empty() ? "Audio" : std::filesystem::path(au.audio_path).stem().string());
            }
            for (int i = 0; i < static_cast<int>(cs.event_cues.size()); ++i) {
                const auto& ev = cs.event_cues[static_cast<usize>(i)];
                draw_marker(3, i, ev.time_sec, !ev.signal_tag.empty() ? ev.signal_tag : (!ev.fx_spec.empty() ? "FX" : "Sub"));
            }

            // Red Playhead vertical cursor
            const f32 phx = x_at(cutscene_.playhead_sec);
            ui.line(phx, tl_y + 2.0f * sc, phx, tl_y + tl_h - 2.0f * sc, 2.0f * sc, col_danger);
            ui.circle_filled(phx, tl_y + ruler_h * 0.5f, 4.5f * sc, col_danger, 10);

            uictx.y += tl_h + 8.0f * sc;
        }

        // ---- 4. Selected Shot / Cue Inline Inspector ----
        if (cutscene_.sel_track == 0 && cutscene_.sel_idx >= 0 && cutscene_.sel_idx < static_cast<int>(cs.camera_shots.size())) {
            auto& s = cs.camera_shots[static_cast<usize>(cutscene_.sel_idx)];
            ui.text(cx, uictx.y, std::format("CAMERA SHOT #{}  —  {}", cutscene_.sel_idx + 1, s.camera_name), 10.2f * sc, col_cam);
            uictx.y += 16.0f * sc;
            changed |= uictx.property_slider(9760u, "Start Time", s.start_sec, 0.0f, cs.duration_sec, col_cam, "%.2f s");
            changed |= uictx.property_slider(9761u, "Duration",   s.duration_sec, 0.2f, cs.duration_sec, col_cam, "%.2f s");
            changed |= uictx.property_slider(9762u, "Blend In",   s.blend_sec, 0.0f, 4.0f, col_accent, "%.2f s");
            changed |= uictx.property_slider(9763u, "Focal (mm)", s.focal_mm, 14.0f, 200.0f, col_amber, "%.0f mm");
            if (uictx.button_at(cx, uictx.y, 130.0f * sc, 22.0f * sc, "Delete Shot", false, col_danger, 9.8f)) {
                cs.camera_shots.erase(cs.camera_shots.begin() + cutscene_.sel_idx);
                cutscene_.sel_idx = -1;
                changed = true;
            }
            uictx.y += 28.0f * sc;
        } else if (cutscene_.sel_track == 1 && cutscene_.sel_idx >= 0 && cutscene_.sel_idx < static_cast<int>(cs.anim_cues.size())) {
            auto& a = cs.anim_cues[static_cast<usize>(cutscene_.sel_idx)];
            ui.text(cx, uictx.y, std::format("ANIMATION CUE #{}", cutscene_.sel_idx + 1), 10.2f * sc, col_cyan);
            uictx.y += 16.0f * sc;
            changed |= uictx.property_slider(9764u, "Time", a.time_sec, 0.0f, cs.duration_sec, col_cyan, "%.2f s");
            changed |= uictx.text_input_box(9765u, cx, uictx.y, cw, 22.0f * sc, a.clip_or_state, "Anim state / clip name",
                                            input, focused_text_id, false, nullptr, ui_time_sec_);
            uictx.y += 26.0f * sc;
            if (uictx.button_at(cx, uictx.y, 130.0f * sc, 22.0f * sc, "Delete Anim Cue", false, col_danger, 9.8f)) {
                cs.anim_cues.erase(cs.anim_cues.begin() + cutscene_.sel_idx);
                cutscene_.sel_idx = -1;
                changed = true;
            }
            uictx.y += 28.0f * sc;
        } else if (cutscene_.sel_track == 2 && cutscene_.sel_idx >= 0 && cutscene_.sel_idx < static_cast<int>(cs.audio_cues.size())) {
            auto& a = cs.audio_cues[static_cast<usize>(cutscene_.sel_idx)];
            ui.text(cx, uictx.y, std::format("AUDIO CUE #{}", cutscene_.sel_idx + 1), 10.2f * sc, col_amber);
            uictx.y += 16.0f * sc;
            changed |= uictx.property_slider(9766u, "Time", a.time_sec, 0.0f, cs.duration_sec, col_amber, "%.2f s");
            changed |= uictx.text_input_box(9767u, cx, uictx.y, cw - 114.0f * sc, 22.0f * sc, a.audio_path, "Audio .wav path...",
                                            input, focused_text_id, false, nullptr, ui_time_sec_);
            if (uictx.button_at(cx + cw - 110.0f * sc, uictx.y, 110.0f * sc, 22.0f * sc, "Use Selected .wav",
                                cb_selected_rel_.ends_with(".wav"), col_amber, 9.4f) && cb_selected_rel_.ends_with(".wav")) {
                a.audio_path = cb_selected_rel_;
                changed = true;
            }
            uictx.y += 26.0f * sc;
            if (uictx.button_at(cx, uictx.y, 130.0f * sc, 22.0f * sc, "Delete Audio Cue", false, col_danger, 9.8f)) {
                cs.audio_cues.erase(cs.audio_cues.begin() + cutscene_.sel_idx);
                cutscene_.sel_idx = -1;
                changed = true;
            }
            uictx.y += 28.0f * sc;
        } else if (cutscene_.sel_track == 3 && cutscene_.sel_idx >= 0 && cutscene_.sel_idx < static_cast<int>(cs.event_cues.size())) {
            auto& e = cs.event_cues[static_cast<usize>(cutscene_.sel_idx)];
            ui.text(cx, uictx.y, std::format("EVENT / FX / SUBTITLE CUE #{}", cutscene_.sel_idx + 1), 10.2f * sc, col_green);
            uictx.y += 16.0f * sc;
            changed |= uictx.property_slider(9768u, "Time", e.time_sec, 0.0f, cs.duration_sec, col_green, "%.2f s");
            changed |= uictx.text_input_box(9769u, cx, uictx.y, (cw - 6.0f * sc) * 0.5f, 22.0f * sc, e.signal_tag, "Signal tag...",
                                            input, focused_text_id, false, nullptr, ui_time_sec_);
            changed |= uictx.text_input_box(9770u, cx + (cw + 6.0f * sc) * 0.5f, uictx.y, (cw - 6.0f * sc) * 0.5f, 22.0f * sc,
                                            e.fx_spec, "VFX preset or .nova.fx.json...",
                                            input, focused_text_id, false, nullptr, ui_time_sec_);
            uictx.y += 26.0f * sc;
            changed |= uictx.text_input_box(9771u, cx, uictx.y, cw, 22.0f * sc, e.subtitle, "On-screen subtitle text...",
                                            input, focused_text_id, false, nullptr, ui_time_sec_);
            uictx.y += 26.0f * sc;
            changed |= uictx.property_slider(9772u, "Subtitle Dur", e.subtitle_dur, 0.5f, 12.0f, col_muted, "%.1f s");
            if (uictx.button_at(cx, uictx.y, 130.0f * sc, 22.0f * sc, "Delete Event Cue", false, col_danger, 9.8f)) {
                cs.event_cues.erase(cs.event_cues.begin() + cutscene_.sel_idx);
                cutscene_.sel_idx = -1;
                changed = true;
            }
            uictx.y += 28.0f * sc;
        }

        if (changed) cutscene_.dirty = true;
        uictx.end_floating_window(win_cutscene_sequencer_);
    }
