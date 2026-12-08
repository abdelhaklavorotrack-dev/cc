    // ============================================================================
    // NOVA Timeline Animation Pro - UI. Drawn in place of the Content Browser while the Anim workspace is
    // active. Immediate mode; the panel owns the mouse from press to release (see ui_press_capture_).
    // ============================================================================

    // ---- State -----------------------------------------------------------------------------------------
    nova::anim::PropertyRegistry anim_reg_;
    nova::anim::AnimLibrary anim_lib_;
    AnimPropIds anim_ids_{};
    bool anim_ready_ = false;
    bool anim_playing_ = false;
    bool anim_loop_ = true;
    bool anim_auto_key_ = true; // active only in the Anim workspace
    bool anim_dirty_eval_ = true;
    u64 anim_last_revision_ = ~0ull;
    f64 anim_play_accum_ = 0.0;
    std::unordered_map<u64, std::array<f32, 9>> anim_snap_;

    // ---- Render Animation (offline sequence): one high-sample frame per loop iteration, PNG per frame ----
    bool anim_render_req_ = false;     // set by the UI, consumed by main.cpp (creates the output folder)
    bool anim_render_active_ = false;
    i32 anim_render_cur_ = 0;          // frame being rendered
    i32 anim_render_start_ = 0;
    i32 anim_render_end_ = 0;
    i32 anim_render_warm_ = 0;         // loop iterations to let the scene / TLAS settle after a frame change
    f64 anim_render_spp_ = 64.0;       // path-tracing samples per frame (1..128)
    f64 anim_render_w_ = 1920.0;       // output width in pixels
    std::string anim_render_dir_;
    bool anim_render_prev_playing_ = false;

    void anim_render_begin(const std::string& dir) {
        anim_init();
        auto& tm = anim_lib_.time;
        anim_render_dir_ = dir;
        anim_render_start_ = static_cast<i32>(tm.frame_start);
        anim_render_end_ = static_cast<i32>(tm.frame_end);
        anim_render_cur_ = anim_render_start_;
        anim_render_prev_playing_ = anim_playing_;
        anim_playing_ = false;
        anim_set_frame(static_cast<f64>(anim_render_cur_));
        anim_render_warm_ = 3;
        anim_render_active_ = true;
    }
    void anim_render_finish(bool cancelled) {
        anim_render_active_ = false;
        anim_playing_ = anim_render_prev_playing_;
        toast(cancelled ? "Render Animation cancelled" : "Render Animation finished -> " + anim_render_dir_);
    }

    bool anim_view_init_ = false;
    f64 anim_view_x0_ = 0.0;     // frame at the left edge of the track area
    f32 anim_ppf_ = 10.0f;       // pixels per frame (before UI scale)
    f32 anim_rows_scroll_ = 0.0f;
    int anim_cap_ = 0;           // mouse capture: 0 none, 1 scrub, 2 pan, 3 key drag, 4 number drag
    bool anim_cap_prev_up_ = false; // all mouse buttons were already up last frame (stuck-capture watchdog)
    u64 anim_cap_guid_ = 0;
    i32 anim_cap_prop_ = -1;
    f64 anim_cap_frame_ = 0.0;
    f32 anim_cap_x_ = 0.0f;
    f64 anim_cap_value_ = 0.0;
    int anim_num_id_ = 0;
    bool anim_sel_valid_ = false;
    u64 anim_sel_guid_ = 0;
    i32 anim_sel_prop_ = -1;
    f64 anim_sel_frame_ = 0.0;
    // ---- Multi key selection (click, Shift+click toggle, Shift+drag box, A all, Alt+A none) ----
    struct AnimKeyRef { u64 guid = 0; i32 prop = -1; f64 frame = 0.0; };
    // ---- Graph Editor (F-Curves) ----
    bool anim_graph_mode_ = false;
    struct AnimCurveKeyRef { u64 guid = 0; u32 prop = 0; u8 arr = 0; f64 frame = 0.0; };
    std::vector<AnimCurveKeyRef> anim_gsel_;
    f32 anim_gv0_ = -1.0f, anim_gv1_ = 1.0f;   // value range shown (bottom / top)
    bool anim_gv_manual_ = false;              // user zoomed the value axis (Ctrl+wheel) -> stop auto-fit
    f64 anim_gdrag_f_ = 0.0; f32 anim_gdrag_v_ = 0.0f; // accumulated drag position (frame, value)
    AnimCurveKeyRef anim_gh_ref_{}; int anim_gh_side_ = 0; // handle being dragged (0 left, 1 right)
    // ---- Right-click menu ----
    bool anim_ctx_open_ = false;
    f32 anim_ctx_x_ = 0.0f, anim_ctx_y_ = 0.0f;

    nova::anim::FCurve* anim_find_curve(u64 guid, u32 prop, u8 arr) {
        auto* b = anim_lib_.find_binding(guid);
        if (!b) return nullptr;
        auto* act = anim_lib_.find_action(b->action_id);
        return act ? act->find(prop, arr) : nullptr;
    }
    [[nodiscard]] bool anim_gkey_selected(u64 guid, u32 prop, u8 arr, f64 f) const noexcept {
        for (const auto& k : anim_gsel_)
            if (k.guid == guid && k.prop == prop && k.arr == arr && std::abs(k.frame - f) < 1e-3) return true;
        return false;
    }
    // Keys the menu / interpolation bar act on: graph selection in Graph mode, dope-sheet selection otherwise.
    template <class Fn>
    u32 anim_for_active_keys(Fn&& fn) {
        if (!anim_graph_mode_) return anim_for_selected_keys(fn);
        u32 n = 0;
        for (const auto& r : anim_gsel_) {
            auto* c = anim_find_curve(r.guid, r.prop, r.arr);
            if (!c) continue;
            const i32 i = c->find_key(r.frame);
            if (i < 0) continue;
            fn(c->keys[static_cast<usize>(i)]);
            c->recalc_handles();
            ++n;
        }
        if (n) { ++anim_lib_.revision; anim_dirty_eval_ = true; scene_dirty = true; }
        return n;
    }
    // Calls fn(key) for the FIRST active selected key only (read-only, no revision bump).
    template <class Fn>
    void anim_for_active_keys_peek(Fn&& fn) {
        if (anim_graph_mode_) {
            for (const auto& r : anim_gsel_)
                if (auto* c = anim_find_curve(r.guid, r.prop, r.arr)) {
                    const i32 i = c->find_key(r.frame);
                    if (i >= 0) { fn(c->keys[static_cast<usize>(i)]); return; }
                }
            return;
        }
        for (const auto& ref : anim_keysel_) {
            auto* b = anim_lib_.find_binding(ref.guid);
            auto* act = b ? anim_lib_.find_action(b->action_id) : nullptr;
            if (!act) continue;
            for (auto& c : act->curves) {
                if (ref.prop >= 0 && c.prop_id != static_cast<u32>(ref.prop)) continue;
                const i32 i = c.find_key(ref.frame);
                if (i >= 0) { fn(c.keys[static_cast<usize>(i)]); return; }
            }
        }
    }
    [[nodiscard]] bool anim_any_active_sel() const noexcept { return anim_graph_mode_ ? !anim_gsel_.empty() : !anim_keysel_.empty(); }
    std::vector<AnimKeyRef> anim_keysel_;
    f32 anim_box_x0_ = 0.0f, anim_box_y0_ = 0.0f;

    [[nodiscard]] bool anim_key_selected(u64 guid, i32 prop, f64 f) const noexcept {
        for (const auto& k : anim_keysel_)
            if (k.guid == guid && k.prop == prop && std::abs(k.frame - f) < 1e-3) return true;
        return false;
    }
    void anim_key_toggle(u64 guid, i32 prop, f64 f) {
        for (usize i = 0; i < anim_keysel_.size(); ++i)
            if (anim_keysel_[i].guid == guid && anim_keysel_[i].prop == prop && std::abs(anim_keysel_[i].frame - f) < 1e-3) {
                anim_keysel_.erase(anim_keysel_.begin() + static_cast<std::ptrdiff_t>(i));
                return;
            }
        anim_keysel_.push_back({guid, prop, f});
    }
    // Run `fn` on every Keyframe covered by the selection (a summary-row key covers every curve of that object).
    template <class Fn>
    u32 anim_for_selected_keys(Fn&& fn) {
        u32 n = 0;
        for (const auto& ref : anim_keysel_) {
            auto* b = anim_lib_.find_binding(ref.guid);
            if (!b) continue;
            auto* act = anim_lib_.find_action(b->action_id);
            if (!act) continue;
            for (auto& c : act->curves) {
                if (ref.prop >= 0 && c.prop_id != static_cast<u32>(ref.prop)) continue;
                const i32 i = c.find_key(ref.frame);
                if (i < 0) continue;
                fn(c.keys[static_cast<usize>(i)]);
                c.recalc_handles();
                ++n;
            }
        }
        if (n) { ++anim_lib_.revision; anim_dirty_eval_ = true; scene_dirty = true; }
        return n;
    }
    // Interpolation presets shown in the timeline bar: 0 Constant, 1 Linear, 2 Smooth, 3 Ease In, 4 Ease Out,
    // 5 Ease In-Out, 6 Bounce, 7 Elastic.
    static void anim_apply_interp_preset(nova::anim::Keyframe& k, int preset) {
        using nova::anim::Interp; using nova::anim::Easing; using nova::anim::HandleType;
        switch (preset) {
        case 0: k.interp = Interp::Constant; break;
        case 1: k.interp = Interp::Linear; break;
        case 2: k.interp = Interp::Bezier; k.h_left = k.h_right = HandleType::AutoClamped; break;
        case 3: k.interp = Interp::Cubic; k.easing = Easing::In; break;
        case 4: k.interp = Interp::Cubic; k.easing = Easing::Out; break;
        case 5: k.interp = Interp::Cubic; k.easing = Easing::InOut; break;
        case 6: k.interp = Interp::Bounce; k.easing = Easing::Out; break;
        case 7: k.interp = Interp::Elastic; k.easing = Easing::Out; break;
        default: break;
        }
    }
    static int anim_interp_preset_of(const nova::anim::Keyframe& k) {
        using nova::anim::Interp; using nova::anim::Easing;
        switch (k.interp) {
        case Interp::Constant: return 0;
        case Interp::Linear: return 1;
        case Interp::Bezier: return 2;
        case Interp::Bounce: return 6;
        case Interp::Elastic: return 7;
        default: return k.easing == Easing::In ? 3 : (k.easing == Easing::Out ? 4 : 5);
        }
    }

    struct AnimRow {
        u64 guid = 0;
        i32 prop = -1; // -1 = whole object (summary row)
        std::string label;
        std::vector<f64> frames;
        bool header = false;
    };

    // Move every key of (guid, prop) at `from` to `to`. Returns true when something moved.
    bool anim_move_keys(u64 guid, i32 prop, f64 from, f64 to) {
        auto* b = anim_lib_.find_binding(guid);
        if (!b) return false;
        auto* act = anim_lib_.find_action(b->action_id);
        if (!act) return false;
        bool moved = false;
        const f32 d = static_cast<f32>(to - from);
        for (auto& c : act->curves) {
            if (prop >= 0 && c.prop_id != static_cast<u32>(prop)) continue;
            const i32 i = c.find_key(from);
            if (i < 0 || c.find_key(to) >= 0) continue;
            auto& k = c.keys[static_cast<usize>(i)];
            k.co.x = static_cast<f32>(to);
            k.handle_left.x += d;
            k.handle_right.x += d;
            c.sort_keys();
            c.recalc_handles();
            moved = true;
        }
        if (moved) { ++anim_lib_.revision; anim_dirty_eval_ = true; scene_dirty = true; }
        return moved;
    }

    u32 anim_delete_keys_at(u64 guid, i32 prop, f64 frame) {
        u32 n = 0;
        for (u32 pid = 0; pid < anim_reg_.all().size(); ++pid) {
            if (prop >= 0 && pid != static_cast<u32>(prop)) continue;
            for (u8 c = 0; c < 4; ++c) if (nova::anim::delete_key(anim_lib_, guid, pid, c, frame)) ++n;
        }
        if (n) { ++anim_lib_.revision; anim_dirty_eval_ = true; scene_dirty = true; }
        return n;
    }

    void anim_build_rows(std::vector<AnimRow>& rows) const {
        auto add_owner = [&](const CraftEntity& e) {
            const auto* b = anim_lib_.find_binding(e.guid);
            const auto* act = b ? anim_lib_.find_action(b->action_id) : nullptr;
            if (!act || act->curves.empty()) return;
            AnimRow head;
            head.guid = e.guid; head.prop = -1; head.label = e.name; head.header = true;
            std::vector<AnimRow> sub;
            for (const auto& c : act->curves) {
                if (c.prop_id == nova::anim::FCurve::kUnresolved) continue;
                const auto* d = anim_reg_.get(c.prop_id);
                if (!d) continue;
                AnimRow* r = nullptr;
                for (auto& s : sub) if (s.prop == static_cast<i32>(c.prop_id)) { r = &s; break; }
                if (!r) { sub.push_back({}); r = &sub.back(); r->guid = e.guid; r->prop = static_cast<i32>(c.prop_id); r->label = d->label; }
                for (const auto& k : c.keys) r->frames.push_back(static_cast<f64>(k.co.x));
            }
            for (auto& s : sub) {
                std::sort(s.frames.begin(), s.frames.end());
                s.frames.erase(std::unique(s.frames.begin(), s.frames.end(),
                                           [](f64 a, f64 b2) { return std::abs(a - b2) < 1e-3; }), s.frames.end());
                head.frames.insert(head.frames.end(), s.frames.begin(), s.frames.end());
            }
            std::sort(head.frames.begin(), head.frames.end());
            head.frames.erase(std::unique(head.frames.begin(), head.frames.end(),
                                          [](f64 a, f64 b2) { return std::abs(a - b2) < 1e-3; }), head.frames.end());
            rows.push_back(std::move(head));
            for (auto& s : sub) rows.push_back(std::move(s));
        };
        bool any_sel = false;
        for (int i = 0; i < static_cast<int>(entities.size()); ++i) {
            if (!is_entity_selected(i)) continue;
            any_sel = true;
            if (entities[static_cast<usize>(i)].guid != 0) add_owner(entities[static_cast<usize>(i)]);
        }
        if (!any_sel) {
            u32 shown = 0;
            for (const auto& e : entities) { if (shown >= 16) break; const usize before = rows.size(); add_owner(e); if (rows.size() > before) ++shown; }
        }
    }

    void draw_anim_timeline(renderer::UiOverlay& ui, const platform::Input& input, f32 px, f32 py, f32 pw, f32 ph,
                            f32 sc, f32 mx, f32 my, bool lmb_down, bool lmb_press, bool blocked) {
        using nova::anim::Frame;
        const auto& T = renderer::kNovaStudioTheme;
        anim_init();
        {
            // Stuck-capture watchdog: a capture whose release handler is not drawn any more (Graph <-> Dope switch
            // mid-drag, hidden number field, panel closed) used to stay set forever, and every key / file click in the
            // bottom panel then did nothing (all clicks require anim_cap_ == 0). The release frame itself still runs
            // its commit (box select etc.); one frame later any leftover capture is cleared.
            const bool all_up = !lmb_down && !input.is_down(platform::MouseButton::Middle);
            if (anim_cap_ != 0 && all_up && anim_cap_prev_up_) anim_cap_ = 0;
            anim_cap_prev_up_ = all_up;
        }
        auto& tm = anim_lib_.time;
        const Vec4 col_key = T.text;
        const Vec4 col_key_sel = T.accent_text;
        const Vec4 col_head = T.muted_text;
        const Vec4 col_play = T.accent_text;
        const auto in_rect = [&](f32 x, f32 y, f32 w, f32 h) { return !blocked && mx >= x && mx <= x + w && my >= y && my <= y + h; };

        ui.rect_rounded(px, py, pw, ph, T.radius_lg * sc, T.panel, T.border, 1.0f * sc);

        // ---- Header -------------------------------------------------------------------------------------
        const f32 hh = 34.0f * sc;
        ui.rect(px + 1.0f * sc, py + hh - 1.0f * sc, pw - 2.0f * sc, 1.0f * sc, T.border);
        const f32 fs = 11.0f * sc;
        f32 hx = px + 10.0f * sc;
        const f32 bs = 26.0f * sc, by = py + (hh - bs) * 0.5f;
        auto tbtn = [&](int kind, bool active) -> bool {
            const bool hov = in_rect(hx, by, bs, bs);
            ui.rect_rounded(hx, by, bs, bs, 6.0f * sc, active ? renderer::ui_tint(T.card, T.accent, 0.35f) : (hov ? T.card_hover : T.card),
                            active ? T.accent : T.border, 1.0f * sc);
            const f32 cx = hx + bs * 0.5f, cy = by + bs * 0.5f, r = 6.0f * sc;
            const Vec4 ink = hov || active ? T.text : T.muted_text;
            switch (kind) {
            case 0: ui.rect(cx - r, cy - r, 2.0f * sc, 2.0f * r, ink); ui.triangle(cx + r, cy - r, cx + r, cy + r, cx - r + 2.0f * sc, cy, ink); break; // |<
            case 1: ui.triangle(cx + r, cy - r, cx + r, cy + r, cx - r, cy, ink); break;                                                          // <
            case 2: // play / pause
                if (anim_playing_) { ui.rect(cx - r * 0.8f, cy - r, r * 0.65f, 2.0f * r, ink); ui.rect(cx + r * 0.15f, cy - r, r * 0.65f, 2.0f * r, ink); }
                else ui.triangle(cx - r * 0.8f, cy - r, cx - r * 0.8f, cy + r, cx + r, cy, active ? T.on_accent : T.positive);
                break;
            case 3: ui.triangle(cx - r, cy - r, cx - r, cy + r, cx + r, cy, ink); break;                                                          // >
            case 4: ui.triangle(cx - r, cy - r, cx - r, cy + r, cx + r - 2.0f * sc, cy, ink); ui.rect(cx + r - 2.0f * sc, cy - r, 2.0f * sc, 2.0f * r, ink); break; // >|
            case 5: ui.circle_filled(cx, cy, r * 0.85f, anim_auto_key_ ? T.danger : T.muted_text, 16); break;                                   // auto key
            case 6: ui.icon(renderer::UiIcon::Reset, cx, cy, 13.0f * sc, ink); break;                                                           // loop
            default: break;
            }
            hx += bs + 4.0f * sc;
            return hov && lmb_press;
        };
        if (anim_render_active_ && input.was_pressed(platform::Key::Escape)) anim_render_finish(true);
        if (anim_render_active_) {
            const std::string pl = std::format("RENDERING  {} / {}", anim_render_cur_ - anim_render_start_ + 1,
                                               anim_render_end_ - anim_render_start_ + 1);
            ui.text(px + pw * 0.5f - ui.measure_text(pl, fs) * 0.5f, py + ph - 20.0f * sc, pl, fs, T.positive);
        }
        if (tbtn(0, false)) anim_set_frame(tm.frame_start);
        if (tbtn(1, false)) { Frame k; if (anim_neighbour_key(false, k)) anim_set_frame(k); else anim_set_frame(anim_frame() - 1.0); }
        if (tbtn(2, anim_playing_)) { anim_playing_ = !anim_playing_; anim_play_accum_ = 0.0; }
        if (tbtn(3, false)) { Frame k; if (anim_neighbour_key(true, k)) anim_set_frame(k); else anim_set_frame(anim_frame() + 1.0); }
        if (tbtn(4, false)) anim_set_frame(tm.frame_end);
        hx += 6.0f * sc;
        if (tbtn(5, anim_auto_key_)) { anim_auto_key_ = !anim_auto_key_; anim_snap_.clear(); toast(anim_auto_key_ ? "Auto-Key ON" : "Auto-Key OFF"); }
        if (tbtn(6, anim_loop_)) anim_loop_ = !anim_loop_;
        {
            const char* l = anim_auto_key_ ? "AUTO-KEY ON" : "Auto-Key off";
            ui.text(hx, py + (hh - fs) * 0.5f, l, fs, anim_auto_key_ ? T.danger : T.muted_text);
            hx += ui.measure_text(l, fs) - 2.0f * sc;
        }
        hx += 10.0f * sc;
        {   // Dope Sheet | Graph Editor switch (Ctrl+Tab)
            const f32 fh = 24.0f * sc, fy = py + (hh - fh) * 0.5f;
            const char* lb[2] = {"Dope Sheet", "Graph"};
            for (int m = 0; m < 2; ++m) {
                const f32 w = ui.measure_text(lb[m], fs) + 16.0f * sc;
                const bool on = (m == 1) == anim_graph_mode_;
                const bool hov = in_rect(hx, fy, w, fh);
                ui.rect_rounded(hx, fy, w, fh, 6.0f * sc, on ? T.accent : (hov ? T.card_hover : T.card), T.border, 1.0f * sc);
                ui.text(hx + 8.0f * sc, fy + (fh - fs) * 0.5f, lb[m], fs, on ? T.on_accent : T.text);
                if (hov && lmb_press && anim_cap_ == 0) anim_graph_mode_ = (m == 1);
                hx += w + 3.0f * sc;
            }
            const bool ctrl_t = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
            if (ctrl_t && input.was_pressed(platform::Key::Tab) && in_rect(px, py, pw, ph)) anim_graph_mode_ = !anim_graph_mode_;
            hx += 8.0f * sc;
        }

        // Drag-number field: press and drag horizontally; Shift = fine.
        auto numfield = [&](int id, std::string_view label, f64 value, f64 lo, f64 hi, f32 w, f64 per_px, const char* fmt) -> f64 {
            const f32 fh = 24.0f * sc, fy = py + (hh - fh) * 0.5f;
            const bool hov = in_rect(hx, fy, w, fh);
            const bool act = anim_cap_ == 4 && anim_num_id_ == id;
            ui.rect_rounded(hx, fy, w, fh, 6.0f * sc, T.well, act ? T.accent : (hov ? T.border_strong : T.border), 1.0f * sc);
            ui.text(hx + 6.0f * sc, fy + (fh - fs) * 0.5f, label, fs, T.muted_text);
            char buf[32];
            std::snprintf(buf, sizeof(buf), fmt, value);
            const f32 tw = ui.measure_text(buf, fs);
            ui.text(hx + w - tw - 6.0f * sc, fy + (fh - fs) * 0.5f, buf, fs, T.text);
            if (hov && lmb_press && anim_cap_ == 0) { anim_cap_ = 4; anim_num_id_ = id; anim_cap_x_ = mx; anim_cap_value_ = value; }
            f64 out = value;
            if (act) {
                if (!lmb_down) anim_cap_ = 0;
                else {
                    const bool fine = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
                    out = std::clamp(anim_cap_value_ + static_cast<f64>(mx - anim_cap_x_) * per_px * (fine ? 0.1 : 1.0) * (1.0 / static_cast<f64>(sc)) * static_cast<f64>(sc), lo, hi);
                }
            }
            hx += w + 6.0f * sc;
            return out;
        };
        {
            const f64 f = numfield(1, "Frame", anim_frame(), tm.frame_start, tm.frame_end, 104.0f * sc, 0.25, "%.0f");
            if (anim_cap_ == 4 && anim_num_id_ == 1) anim_set_frame(f);
            const f64 s = numfield(2, "Start", tm.frame_start, -100000.0, tm.frame_end, 92.0f * sc, 0.25, "%.0f");
            if (anim_cap_ == 4 && anim_num_id_ == 2) tm.frame_start = static_cast<i32>(std::round(s));
            const f64 e = numfield(3, "End", tm.frame_end, tm.frame_start, 100000.0, 88.0f * sc, 0.25, "%.0f");
            if (anim_cap_ == 4 && anim_num_id_ == 3) tm.frame_end = static_cast<i32>(std::round(e));
            const f64 fp = numfield(4, "FPS", tm.fps, 1.0, 240.0, 82.0f * sc, 0.1, "%.0f");
            if (anim_cap_ == 4 && anim_num_id_ == 4) tm.fps = static_cast<f32>(std::round(fp));
            if (px + pw - hx > 640.0f * sc) {
                const f64 sp = numfield(5, "SPP", anim_render_spp_, 1.0, 128.0, 84.0f * sc, 0.25, "%.0f");
                if (anim_cap_ == 4 && anim_num_id_ == 5) anim_render_spp_ = std::round(sp);
                const f64 rw = numfield(6, "Width", anim_render_w_, 640.0, 7680.0, 108.0f * sc, 4.0, "%.0f");
                if (anim_cap_ == 4 && anim_num_id_ == 6) anim_render_w_ = std::round(rw / 8.0) * 8.0;
            }
        }
        // Key / Delete / Marker buttons (right aligned)
        {
            const f32 kw = 84.0f * sc, dw = 84.0f * sc, mw = 76.0f * sc, rw_ = 96.0f * sc;
            f32 rx = px + pw - 10.0f * sc - kw - dw - mw - rw_ - 12.0f * sc;
            auto tx_btn = [&](f32 w, std::string_view label, const Vec4& accent) -> bool {
                const f32 fh = 24.0f * sc, fy = py + (hh - fh) * 0.5f;
                const bool hov = in_rect(rx, fy, w, fh);
                ui.rect_rounded(rx, fy, w, fh, 6.0f * sc, hov ? renderer::ui_tint(T.card_hover, accent, 0.25f) : T.card, accent, 1.0f * sc);
                const f32 tw = ui.measure_text(label, fs);
                ui.text(rx + (w - tw) * 0.5f, fy + (fh - fs) * 0.5f, label, fs, T.text);
                rx += w + 4.0f * sc;
                return hov && lmb_press;
            };
            if (rx > hx) {
                if (tx_btn(kw, "Key [K]", T.warning)) anim_key_selection();
                if (tx_btn(dw, "Del [Alt+K]", T.danger)) anim_unkey_selection();
                if (tx_btn(mw, "Marker [M]", T.accent)) anim_add_marker();
                if (anim_render_active_) {
                    if (tx_btn(rw_, "Cancel [Esc]", T.danger)) anim_render_finish(true);
                } else if (tx_btn(rw_, "Render", T.positive)) {
                    anim_render_req_ = true;
                }
            }
        }

        // ---- Layout of the body ------------------------------------------------------------------------
        const f32 lab_w = 170.0f * sc;
        const f32 bx = px + 1.0f * sc, bw = pw - 2.0f * sc;
        const f32 tx0 = bx + lab_w;                    // track area left
        const f32 tw_ = std::max(60.0f * sc, bw - lab_w); // track area width
        const f32 ruler_y = py + hh, ruler_h = 24.0f * sc;
        const f32 rows_y = ruler_y + ruler_h, rows_h = std::max(10.0f, py + ph - rows_y - 4.0f * sc);
        const f32 row_h = 22.0f * sc;

        if (!anim_view_init_) {
            anim_ppf_ = std::clamp((tw_ / sc - 24.0f) / static_cast<f32>(std::max(10, tm.frame_end - tm.frame_start + 4)), 1.5f, 80.0f);
            anim_view_x0_ = tm.frame_start - 2.0;
            anim_view_init_ = true;
        }
        const f32 ppf = anim_ppf_ * sc;
        auto f2x = [&](f64 f) { return tx0 + static_cast<f32>((f - anim_view_x0_) * static_cast<f64>(ppf)); };
        auto x2f = [&](f32 x) { return anim_view_x0_ + static_cast<f64>((x - tx0) / ppf); };

        // Ruler background + out-of-range shading
        ui.rect(tx0, ruler_y, tw_, ruler_h, T.chrome);
        ui.rect(bx, ruler_y, lab_w, ruler_h, T.chrome);
        ui.rect(bx, rows_y, bw, rows_h, T.well);
        ui.push_clip(tx0, ruler_y, tw_, py + ph - ruler_y);
        const f32 xs = std::clamp(f2x(tm.frame_start), tx0, tx0 + tw_), xe = std::clamp(f2x(tm.frame_end + 1.0), tx0, tx0 + tw_);
        ui.rect(tx0, rows_y, xs - tx0, rows_h, Vec4{0, 0, 0, 0.28f});
        ui.rect(xe, rows_y, tx0 + tw_ - xe, rows_h, Vec4{0, 0, 0, 0.28f});

        // Ticks
        {
            static constexpr f64 kSteps[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 500, 1000, 5000};
            f64 lab = kSteps[11];
            for (f64 s : kSteps) if (static_cast<f64>(s) * static_cast<f64>(ppf) >= 52.0 * static_cast<f64>(sc)) { lab = s; break; }
            const f64 f_lo = std::floor(x2f(tx0)), f_hi = std::ceil(x2f(tx0 + tw_));
            for (f64 f = std::floor(f_lo / lab) * lab; f <= f_hi; f += lab) {
                const f32 x = f2x(f);
                ui.rect(x, ruler_y + ruler_h - 8.0f * sc, 1.0f * sc, 8.0f * sc, T.border_strong);
                ui.rect(x, rows_y, 1.0f * sc, rows_h, Vec4{1, 1, 1, 0.045f});
                char b[16]; std::snprintf(b, sizeof(b), "%.0f", f);
                ui.text(x + 3.0f * sc, ruler_y + 3.0f * sc, b, 10.0f * sc, T.muted_text);
            }
            if (ppf >= 6.0f * sc)
                for (f64 f = std::floor(f_lo); f <= f_hi; f += 1.0)
                    ui.rect(f2x(f), ruler_y + ruler_h - 4.0f * sc, 1.0f * sc, 4.0f * sc, T.border);
        }

        // The open right-click menu owns the mouse: nothing underneath may react to its clicks.
        // 3-column menu (Interpolation | Handles | Keys) so every item fits inside the short timeline panel.
        static constexpr int kCtxRows = 9; // tallest column (header + 8 items)
        const f32 ctx_col_w = 150.0f * sc;
        const f32 ctx_w = ctx_col_w * 3.0f + 16.0f * sc;
        const f32 ctx_head = 22.0f * sc;
        const f32 ctx_ih = std::clamp((ph - 16.0f * sc - ctx_head) / static_cast<f32>(kCtxRows), 15.0f * sc, 21.0f * sc);
        const f32 ctx_h = ctx_head + ctx_ih * static_cast<f32>(kCtxRows) + 10.0f * sc;
        const bool ctx_hover = anim_ctx_open_ && mx >= anim_ctx_x_ && mx <= anim_ctx_x_ + ctx_w &&
                               my >= anim_ctx_y_ && my <= anim_ctx_y_ + ctx_h;
        const bool lmb_press_raw = lmb_press;
        if (anim_ctx_open_) lmb_press = false;

        // Rows
        std::vector<AnimRow> rows;
        anim_build_rows(rows);
        const f32 content_h = static_cast<f32>(rows.size()) * row_h;
        const f32 max_scroll = std::max(0.0f, content_h - rows_h);
        anim_rows_scroll_ = std::clamp(anim_rows_scroll_, 0.0f, max_scroll);
        const bool over_body = in_rect(bx, rows_y, bw, rows_h);
        const bool over_ruler = in_rect(tx0, ruler_y, tw_, ruler_h);
        const f32 dia = 5.5f * sc;
        bool diamond_hit = false;
        const f64 cur = anim_frame();

        for (usize ri = 0; ri < rows.size(); ++ri) {
            const AnimRow& r = rows[ri];
            const f32 ry = rows_y + static_cast<f32>(ri) * row_h - anim_rows_scroll_;
            if (ry + row_h < rows_y || ry > rows_y + rows_h) continue;
            const bool row_hov = in_rect(bx, ry, bw, row_h) && my >= rows_y && my <= rows_y + rows_h;
            if (r.header) ui.rect(bx, ry, bw, row_h, Vec4{1, 1, 1, 0.045f});
            else if (row_hov) ui.rect(bx, ry, bw, row_h, Vec4{1, 1, 1, 0.025f});
            ui.rect(bx, ry + row_h - 1.0f, bw, 1.0f, Vec4{0, 0, 0, 0.35f});
            // Keys
            const f32 cy = ry + row_h * 0.5f;
            if (!anim_graph_mode_) for (f64 f : r.frames) {
                const f32 x = f2x(f);
                if (x < tx0 - dia || x > tx0 + tw_ + dia) continue;
                bool sel = anim_key_selected(r.guid, r.prop, f);
                if (anim_cap_ == 5) { // live box-select preview / commit on release
                    const f32 bx0 = std::min(anim_box_x0_, mx), bx1 = std::max(anim_box_x0_, mx);
                    const f32 by0 = std::min(anim_box_y0_, my), by1 = std::max(anim_box_y0_, my);
                    const bool inside = x >= bx0 && x <= bx1 && cy >= by0 && cy <= by1;
                    if (inside && !lmb_down && !sel) anim_keysel_.push_back({r.guid, r.prop, f});
                    sel = sel || inside;
                }
                const bool at_cur = std::abs(cur - f) < 0.5;
                const Vec4 c = sel ? col_key_sel : (r.header ? col_head : (at_cur ? T.warning : col_key));
                const f32 d = r.header ? dia * 0.85f : dia;
                ui.triangle(x - d, cy, x, cy - d, x, cy + d, c);
                ui.triangle(x + d, cy, x, cy - d, x, cy + d, c);
                if (!blocked && anim_cap_ == 0 && lmb_press && my >= rows_y && my <= rows_y + rows_h && mx >= tx0 &&
                    std::abs(mx - x) <= dia + 1.0f * sc && std::abs(my - cy) <= dia + 2.0f * sc) {
                    const bool shift_k = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
                    diamond_hit = true;
                    if (shift_k) {
                        anim_key_toggle(r.guid, r.prop, f); // Shift+click: add / remove, no drag
                    } else {
                        if (!anim_key_selected(r.guid, r.prop, f)) { anim_keysel_.clear(); anim_keysel_.push_back({r.guid, r.prop, f}); }
                        anim_cap_ = 3; anim_cap_guid_ = r.guid; anim_cap_prop_ = r.prop; anim_cap_frame_ = f;
                        anim_sel_valid_ = true; anim_sel_guid_ = r.guid; anim_sel_prop_ = r.prop; anim_sel_frame_ = f;
                        push_undo("Move Keyframe");
                    }
                }
            }
        }
        // Row labels (opaque column drawn after keys so clipped keys never overlap)
        ui.pop_clip();
        ui.rect(bx, rows_y, lab_w, rows_h, T.panel_header);
        ui.push_clip(bx, rows_y, lab_w, rows_h);
        for (usize ri = 0; ri < rows.size(); ++ri) {
            const AnimRow& r = rows[ri];
            const f32 ry = rows_y + static_cast<f32>(ri) * row_h - anim_rows_scroll_;
            if (ry + row_h < rows_y || ry > rows_y + rows_h) continue;
            ui.rect(bx, ry + row_h - 1.0f, lab_w, 1.0f, Vec4{0, 0, 0, 0.35f});
            if (r.header) {
                ui.icon(renderer::UiIcon::Cube, bx + 14.0f * sc, ry + row_h * 0.5f, 12.0f * sc, T.accent);
                ui.text(bx + 26.0f * sc, ry + (row_h - fs) * 0.5f, r.label, fs, T.text);
            } else {
                ui.text(bx + 30.0f * sc, ry + (row_h - fs) * 0.5f, r.label, fs, T.muted_text);
            }
        }
        ui.pop_clip();
        ui.rect(tx0 - 1.0f * sc, ruler_y, 1.0f * sc, py + ph - ruler_y, T.border);
        if (rows.empty()) {
            const char* msg = anim_auto_key_ ? "Auto-Key is ON: move a selected object to create keys."
                                             : "Select an object and press K (or the Key button) to add a keyframe.";
            const f32 mw2 = ui.measure_text(msg, 12.0f * sc);
            ui.text(tx0 + (tw_ - mw2) * 0.5f, rows_y + rows_h * 0.5f - 6.0f * sc, msg, 12.0f * sc, T.muted_text);
        }

        ui.push_clip(tx0, ruler_y, tw_, py + ph - ruler_y);
        // Markers
        for (usize mi = 0; mi < anim_lib_.markers.size();) {
            auto& m = anim_lib_.markers[mi];
            const f32 x = f2x(m.frame);
            const f32 my0 = ruler_y + ruler_h - 11.0f * sc;
            ui.rect(x, rows_y, 1.0f * sc, rows_h, Vec4{T.warning.x, T.warning.y, T.warning.z, 0.30f});
            ui.triangle(x, my0, x - 5.0f * sc, my0 + 9.0f * sc, x + 5.0f * sc, my0 + 9.0f * sc, T.warning);
            if (!m.name.empty()) ui.text(x + 7.0f * sc, ruler_y + 2.0f * sc, m.name, 9.5f * sc, T.warning);
            const bool hov = in_rect(x - 6.0f * sc, my0, 12.0f * sc, 10.0f * sc);
            if (hov && lmb_press && anim_cap_ == 0) { anim_set_frame(m.frame); diamond_hit = true; }
            if (hov && input.was_pressed(platform::MouseButton::Right)) {
                anim_lib_.markers.erase(anim_lib_.markers.begin() + static_cast<std::ptrdiff_t>(mi));
                ++anim_lib_.revision; scene_dirty = true;
                continue;
            }
            ++mi;
        }

        // Playhead
        {
            const f32 x = f2x(cur);
            ui.rect(x - 0.5f * sc, ruler_y, 2.0f * sc, py + ph - ruler_y, col_play);
            char b[16]; std::snprintf(b, sizeof(b), "%.0f", cur);
            const f32 lw = ui.measure_text(b, 10.5f * sc) + 10.0f * sc;
            ui.rect_rounded(x - lw * 0.5f, ruler_y + 1.0f * sc, lw, 15.0f * sc, 4.0f * sc, col_play);
            ui.text(x - lw * 0.5f + 5.0f * sc, ruler_y + 3.0f * sc, b, 10.5f * sc, T.on_accent);
        }
        ui.pop_clip();

        // ---- Graph Editor -----------------------------------------------------------------------------------
        if (anim_graph_mode_) {
            struct GCurve { u64 guid; u32 prop; u8 arr; nova::anim::FCurve* c; Vec4 col; };
            std::vector<GCurve> gcs;
            const Vec4 kAx[4] = {T.axis_x, T.axis_y, T.axis_z, T.warning};
            for (const auto& r : rows) {
                if (r.header) continue;
                auto* b = anim_lib_.find_binding(r.guid);
                auto* act = b ? anim_lib_.find_action(b->action_id) : nullptr;
                if (!act) continue;
                for (auto& c : act->curves)
                    if (c.prop_id == static_cast<u32>(r.prop) && !c.keys.empty() && !c.hide)
                        gcs.push_back({r.guid, c.prop_id, c.array_index, &c, kAx[c.array_index & 3u]});
            }
            const f32 gpad = 14.0f * sc;
            const f32 gy0 = rows_y + gpad, gy1 = rows_y + rows_h - gpad;
            // Auto-fit the value axis to keys + handles (frozen while dragging or after Ctrl+wheel zoom)
            const bool dragging_g = anim_cap_ == 6 || anim_cap_ == 7;
            if (!anim_gv_manual_ && !dragging_g && !gcs.empty()) {
                f32 lo = 1e30f, hi = -1e30f;
                for (const auto& g : gcs)
                    for (const auto& k : g.c->keys) {
                        lo = std::min({lo, k.co.y, k.handle_left.y, k.handle_right.y});
                        hi = std::max({hi, k.co.y, k.handle_left.y, k.handle_right.y});
                    }
                if (hi - lo < 1e-3f) { lo -= 0.5f; hi += 0.5f; }
                const f32 m = (hi - lo) * 0.08f;
                anim_gv0_ = lo - m; anim_gv1_ = hi + m;
            }
            const f32 gspan = std::max(anim_gv1_ - anim_gv0_, 1e-5f);
            auto v2y = [&](f32 v) { return gy1 - (v - anim_gv0_) / gspan * (gy1 - gy0); };
            auto y2v = [&](f32 y) { return anim_gv0_ + (gy1 - y) / std::max(gy1 - gy0, 1.0f) * gspan; };

            ui.push_clip(tx0, rows_y, tw_, rows_h);
            ui.rect(tx0, rows_y, tw_, rows_h, Vec4{0.0f, 0.0f, 0.0f, 0.18f});
            // value grid
            {
                const f32 raw = gspan / 5.0f;
                const f32 p10 = std::pow(10.0f, std::floor(std::log10(std::max(raw, 1e-6f))));
                const f32 step = raw / p10 < 2.0f ? p10 : (raw / p10 < 5.0f ? 2.0f * p10 : 5.0f * p10);
                for (f32 v = std::ceil(anim_gv0_ / step) * step; v <= anim_gv1_; v += step) {
                    const f32 y = v2y(v);
                    ui.rect(tx0, y, tw_, 1.0f, Vec4{1, 1, 1, std::abs(v) < step * 0.01f ? 0.16f : 0.05f});
                    char b[24]; std::snprintf(b, sizeof(b), "%.3g", v);
                    ui.text(tx0 + 4.0f * sc, y - 12.0f * sc, b, 9.5f * sc, T.muted_text);
                }
            }
            // curves (sampled per 3 px)
            for (const auto& g : gcs) {
                f32 lx = tx0, ly = v2y(g.c->eval(x2f(tx0)));
                for (f32 x = tx0 + 3.0f * sc; x <= tx0 + tw_ + 3.0f * sc; x += 3.0f * sc) {
                    const f32 y = v2y(g.c->eval(x2f(x)));
                    ui.line(lx, ly, x, y, 1.6f * sc, g.col);
                    lx = x; ly = y;
                }
            }
            // keys + handles of selected keys; hit testing
            const f32 kr = 4.2f * sc, hr = 3.4f * sc;
            bool g_hit = false;
            const bool shift_g = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
            for (const auto& g : gcs) {
                for (const auto& k : g.c->keys) {
                    const f64 kf = static_cast<f64>(k.co.x);
                    const f32 x = f2x(kf), y = v2y(k.co.y);
                    const bool sel = anim_gkey_selected(g.guid, g.prop, g.arr, kf);
                    if (sel && k.interp == nova::anim::Interp::Bezier) {
                        const f32 hx_l = f2x(k.handle_left.x), hy_l = v2y(k.handle_left.y);
                        const f32 hx_r = f2x(k.handle_right.x), hy_r = v2y(k.handle_right.y);
                        ui.line(hx_l, hy_l, x, y, 1.0f * sc, Vec4{1, 1, 1, 0.55f});
                        ui.line(x, y, hx_r, hy_r, 1.0f * sc, Vec4{1, 1, 1, 0.55f});
                        ui.circle_filled(hx_l, hy_l, hr, T.warning, 12);
                        ui.circle_filled(hx_r, hy_r, hr, T.warning, 12);
                        if (!g_hit && lmb_press && anim_cap_ == 0) {
                            for (int side = 0; side < 2; ++side) {
                                const f32 hx2 = side ? hx_r : hx_l, hy2 = side ? hy_r : hy_l;
                                if (std::hypot(mx - hx2, my - hy2) <= hr + 3.0f * sc) {
                                    anim_cap_ = 7; anim_gh_ref_ = {g.guid, g.prop, g.arr, kf}; anim_gh_side_ = side;
                                    push_undo("Edit Handle");
                                    g_hit = true;
                                    break;
                                }
                            }
                        }
                    }
                    ui.circle_filled(x, y, kr + 1.4f * sc, sel ? T.text : g.col, 12);
                    ui.circle_filled(x, y, kr, sel ? col_key_sel : T.well, 12);
                    const bool over_k = std::hypot(mx - x, my - y) <= kr + 3.0f * sc;
                    if (!g_hit && over_k && lmb_press && anim_cap_ == 0 && my >= rows_y) {
                        g_hit = true;
                        if (shift_g) {
                            bool removed = false;
                            for (usize i = 0; i < anim_gsel_.size(); ++i)
                                if (anim_gsel_[i].guid == g.guid && anim_gsel_[i].prop == g.prop && anim_gsel_[i].arr == g.arr &&
                                    std::abs(anim_gsel_[i].frame - kf) < 1e-3) { anim_gsel_.erase(anim_gsel_.begin() + static_cast<std::ptrdiff_t>(i)); removed = true; break; }
                            if (!removed) anim_gsel_.push_back({g.guid, g.prop, g.arr, kf});
                        } else {
                            if (!sel) { anim_gsel_.clear(); anim_gsel_.push_back({g.guid, g.prop, g.arr, kf}); }
                            anim_cap_ = 6; anim_gdrag_f_ = x2f(mx); anim_gdrag_v_ = y2v(my);
                            push_undo("Move Keyframe");
                        }
                    }
                    // RMB on an unselected key selects it before the menu opens
                    if (over_k && input.was_pressed(platform::MouseButton::Right) && !sel) {
                        anim_gsel_.clear(); anim_gsel_.push_back({g.guid, g.prop, g.arr, kf});
                    }
                }
            }
            if (anim_cap_ == 8) { // graph marquee: draw, commit on release
                const f32 bx0 = std::min(anim_box_x0_, mx), bx1 = std::max(anim_box_x0_, mx);
                const f32 by0 = std::min(anim_box_y0_, my), by1 = std::max(anim_box_y0_, my);
                ui.rect_rounded(bx0, by0, bx1 - bx0, by1 - by0, 2.0f * sc, T.selected, T.accent, 1.0f * sc);
                if (!lmb_down) {
                    for (const auto& g : gcs)
                        for (const auto& k : g.c->keys) {
                            const f64 kf = static_cast<f64>(k.co.x);
                            const f32 x = f2x(kf), y = v2y(k.co.y);
                            if (x >= bx0 && x <= bx1 && y >= by0 && y <= by1 && !anim_gkey_selected(g.guid, g.prop, g.arr, kf))
                                anim_gsel_.push_back({g.guid, g.prop, g.arr, kf});
                        }
                    anim_cap_ = 0;
                }
            }
            ui.pop_clip();
            if (g_hit) diamond_hit = true;
            else if (lmb_press && anim_cap_ == 0 && over_body && mx >= tx0) {
                if (!shift_g) anim_gsel_.clear();
                anim_cap_ = 8; anim_box_x0_ = mx; anim_box_y0_ = my; // drag on empty graph = box select (Shift adds)
                diamond_hit = true;
            }
            if (gcs.empty()) {
                const char* msg = "No animated curves. Key an object (K) to edit its F-Curves here.";
                ui.text(tx0 + 12.0f * sc, rows_y + rows_h * 0.5f, msg, 12.0f * sc, T.muted_text);
            }
            // Ctrl+wheel = zoom values, Home = frame all
            const f32 gwheel = input.wheel_delta();
            const bool ctrl_g = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
            if (over_body && mx >= tx0 && ctrl_g && std::abs(gwheel) > 0.01f) {
                const f32 anchor = y2v(my);
                const f32 k = std::pow(0.87f, gwheel);
                anim_gv0_ = anchor + (anim_gv0_ - anchor) * k;
                anim_gv1_ = anchor + (anim_gv1_ - anchor) * k;
                anim_gv_manual_ = true;
            }
            if (over_body && input.was_pressed(platform::Key::Home)) anim_gv_manual_ = false;

            // drag selected keys (frame snaps to whole frames, value is free)
            if (anim_cap_ == 6) {
                if (!lmb_down) anim_cap_ = 0;
                else {
                    const f64 df = std::round(x2f(mx) - anim_gdrag_f_);
                    const f32 dv = y2v(my) - anim_gdrag_v_;
                    bool can_x = std::abs(df) >= 1.0;
                    if (can_x) // refuse a frame move that would land on an unselected key of the same curve
                        for (const auto& r : anim_gsel_)
                            if (auto* c = anim_find_curve(r.guid, r.prop, r.arr)) {
                                const i32 j = c->find_key(r.frame + df);
                                if (j >= 0 && !anim_gkey_selected(r.guid, r.prop, r.arr, r.frame + df)) can_x = false;
                            }
                    const f32 dxf = can_x ? static_cast<f32>(df) : 0.0f;
                    if (dxf != 0.0f || std::abs(dv) > 0.0f) {
                        for (auto& r : anim_gsel_) {
                            auto* c = anim_find_curve(r.guid, r.prop, r.arr);
                            if (!c) continue;
                            const i32 i = c->find_key(r.frame);
                            if (i < 0) continue;
                            auto& k = c->keys[static_cast<usize>(i)];
                            k.co.x += dxf; k.co.y += dv;
                            k.handle_left.x += dxf; k.handle_left.y += dv;
                            k.handle_right.x += dxf; k.handle_right.y += dv;
                            r.frame += static_cast<f64>(dxf);
                        }
                        for (auto& r : anim_gsel_)
                            if (auto* c = anim_find_curve(r.guid, r.prop, r.arr)) { c->sort_keys(); c->recalc_handles(); }
                        if (can_x) anim_gdrag_f_ += df;
                        anim_gdrag_v_ += dv;
                        ++anim_lib_.revision; anim_dirty_eval_ = true; scene_dirty = true;
                    }
                }
            } else if (anim_cap_ == 7) {
                if (!lmb_down) anim_cap_ = 0;
                else if (auto* c = anim_find_curve(anim_gh_ref_.guid, anim_gh_ref_.prop, anim_gh_ref_.arr)) {
                    const i32 i = c->find_key(anim_gh_ref_.frame);
                    if (i >= 0) {
                        auto& k = c->keys[static_cast<usize>(i)];
                        const bool free_h = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt); // Alt = break the handle
                        const f32 fx = static_cast<f32>(x2f(mx)), fy = y2v(my);
                        auto& h = anim_gh_side_ ? k.handle_right : k.handle_left;
                        auto& o = anim_gh_side_ ? k.handle_left : k.handle_right;
                        h.x = anim_gh_side_ ? std::max(fx, k.co.x) : std::min(fx, k.co.x);
                        h.y = fy;
                        if (anim_gh_side_) k.h_right = free_h ? nova::anim::HandleType::Free : nova::anim::HandleType::Aligned;
                        else k.h_left = free_h ? nova::anim::HandleType::Free : nova::anim::HandleType::Aligned;
                        if (!free_h) { // keep the opposite handle collinear (same length), so the curve stays smooth
                            (anim_gh_side_ ? k.h_left : k.h_right) = nova::anim::HandleType::Aligned;
                            const f32 dxh = h.x - k.co.x, dyh = h.y - k.co.y;
                            const f32 dl = std::hypot(dxh, dyh);
                            const f32 ol = std::hypot(o.x - k.co.x, o.y - k.co.y);
                            if (dl > 1e-6f) { o.x = k.co.x - dxh / dl * ol; o.y = k.co.y - dyh / dl * ol; }
                        }
                        ++anim_lib_.revision; anim_dirty_eval_ = true; scene_dirty = true;
                    }
                }
            }
        }

        // ---- Interpolation bar (selected keys) -----------------------------------------------------------
        if (!anim_graph_mode_ && !anim_keysel_.empty()) {
            static constexpr const char* kIp[] = {"Constant", "Linear", "Smooth", "Ease In", "Ease Out", "In-Out", "Bounce", "Elastic"};
            int cur_ip = -1;
            {
                const auto& ref = anim_keysel_.front();
                if (auto* b = anim_lib_.find_binding(ref.guid))
                    if (auto* act = anim_lib_.find_action(b->action_id))
                        for (auto& c : act->curves) {
                            if (ref.prop >= 0 && c.prop_id != static_cast<u32>(ref.prop)) continue;
                            const i32 i = c.find_key(ref.frame);
                            if (i >= 0) { cur_ip = anim_interp_preset_of(c.keys[static_cast<usize>(i)]); break; }
                        }
            }
            const f32 ifs = 10.5f * sc, bh2 = 20.0f * sc, pad = 6.0f * sc;
            f32 total = pad;
            for (const char* l : kIp) total += ui.measure_text(l, ifs) + 2.0f * pad;
            const std::string cnt = std::format("{} key{}", anim_keysel_.size(), anim_keysel_.size() == 1 ? "" : "s");
            total += ui.measure_text(cnt, ifs) + pad;
            f32 ix = std::max(tx0 + 4.0f * sc, tx0 + tw_ - total - 8.0f * sc);
            const f32 iy = rows_y + 4.0f * sc;
            ui.rect_rounded(ix - 2.0f * sc, iy - 2.0f * sc, total + 4.0f * sc, bh2 + 4.0f * sc, 7.0f * sc, T.card, T.border_strong, 1.0f * sc);
            ui.text(ix + pad * 0.5f, iy + (bh2 - ifs) * 0.5f, cnt, ifs, T.muted_text);
            ix += ui.measure_text(cnt, ifs) + pad;
            for (int k = 0; k < 8; ++k) {
                const f32 w = ui.measure_text(kIp[k], ifs) + 2.0f * pad;
                const bool hov = in_rect(ix, iy, w, bh2);
                const bool on = (k == cur_ip);
                if (on || hov) ui.rect_rounded(ix, iy, w, bh2, 5.0f * sc, on ? T.accent : T.card_hover);
                ui.text(ix + pad, iy + (bh2 - ifs) * 0.5f, kIp[k], ifs, on ? T.on_accent : T.text);
                if (hov) {
                    diamond_hit = true; // the bar owns the click
                    if (lmb_press && anim_cap_ == 0) {
                        push_undo("Keyframe Interpolation");
                        anim_for_selected_keys([k](nova::anim::Keyframe& kf) { anim_apply_interp_preset(kf, k); });
                        toast(std::format("Interpolation: {}", kIp[k]));
                    }
                }
                ix += w;
            }
            // T cycles the interpolation of the selected keys (Blender habit)
            if (over_body && input.was_pressed(platform::Key::T)) {
                const int nx = (cur_ip + 1) % 8;
                push_undo("Keyframe Interpolation");
                anim_for_selected_keys([nx](nova::anim::Keyframe& kf) { anim_apply_interp_preset(kf, nx); });
                toast(std::format("Interpolation: {}", kIp[nx]));
            }
        }
        // A = select all keys, Alt+A = none
        if (!anim_graph_mode_ && over_body && input.was_pressed(platform::Key::A)) {
            const bool alt_a = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);
            anim_keysel_.clear();
            if (!alt_a)
                for (const auto& r : rows)
                    for (f64 f : r.frames) anim_keysel_.push_back({r.guid, r.prop, f});
        }
        if (anim_cap_ == 5) { // box outline
            const f32 bx0 = std::min(anim_box_x0_, mx), by0 = std::min(anim_box_y0_, my);
            ui.rect_rounded(bx0, by0, std::abs(mx - anim_box_x0_), std::abs(my - anim_box_y0_), 2.0f * sc,
                            T.selected, T.accent, 1.0f * sc);
        }

        // ---- Mouse interaction -------------------------------------------------------------------------
        const bool mmb = input.is_down(platform::MouseButton::Middle);
        const bool alt = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);
        if (anim_cap_ == 0 && !diamond_hit) {
            const bool shift_b = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
            if (anim_graph_mode_ && over_body && mx >= tx0 && !over_ruler) {
                // graph mode: empty-space clicks only deselect (handled above); scrub on the ruler
            } else if (over_body && mx >= tx0 && lmb_press && shift_b && !alt) {
                anim_cap_ = 5; anim_box_x0_ = mx; anim_box_y0_ = my; // Shift+drag on empty space = box select
            } else if ((over_ruler || (over_body && mx >= tx0)) && lmb_press && !alt) {
                anim_cap_ = 1;
                if (over_body) anim_keysel_.clear(); // click on empty track space deselects
                anim_sel_valid_ = anim_sel_valid_ && !over_ruler ? false : anim_sel_valid_;
            } else if (over_body && mx >= tx0 && (mmb || (alt && lmb_down))) {
                anim_cap_ = 2; anim_cap_x_ = mx; anim_cap_value_ = anim_view_x0_;
            }
        }
        if (anim_cap_ == 5) {
            if (!lmb_down) anim_cap_ = 0; // keys were added in the draw loop on release
        } else if (anim_cap_ == 1) {
            if (!lmb_down) anim_cap_ = 0; else anim_set_frame(x2f(mx));
        } else if (anim_cap_ == 2) {
            if (!(mmb || lmb_down)) anim_cap_ = 0;
            else anim_view_x0_ = anim_cap_value_ - static_cast<f64>((mx - anim_cap_x_) / ppf);
        } else if (anim_cap_ == 3) {
            if (!lmb_down) anim_cap_ = 0;
            else {
                const f64 target = std::round(x2f(mx));
                const f64 delta = target - anim_cap_frame_;
                if (std::abs(delta) >= 1.0) {
                    // Move every selected key by the same delta (order avoids keys overwriting each other).
                    std::vector<usize> order(anim_keysel_.size());
                    for (usize i = 0; i < order.size(); ++i) order[i] = i;
                    std::sort(order.begin(), order.end(), [&](usize a, usize b) {
                        return delta > 0 ? anim_keysel_[a].frame > anim_keysel_[b].frame : anim_keysel_[a].frame < anim_keysel_[b].frame;
                    });
                    bool any = false;
                    for (usize i : order) {
                        auto& k = anim_keysel_[i];
                        if (anim_move_keys(k.guid, k.prop, k.frame, k.frame + delta)) { k.frame += delta; any = true; }
                    }
                    if (any) { anim_cap_frame_ = target; anim_sel_frame_ = target; }
                }
            }
        }
        // Wheel: zoom around the cursor (Shift = scroll rows)
        const f32 wheel = input.wheel_delta();
        const bool ctrl_w = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
        if (over_body && std::abs(wheel) > 0.01f && !(anim_graph_mode_ && ctrl_w)) {
            if (input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift)) {
                anim_rows_scroll_ = std::clamp(anim_rows_scroll_ - wheel * row_h * 2.0f, 0.0f, max_scroll);
            } else if (mx >= tx0) {
                const f64 anchor = x2f(mx);
                anim_ppf_ = std::clamp(anim_ppf_ * std::pow(1.15f, wheel), 1.5f, 120.0f);
                anim_view_x0_ = anchor - static_cast<f64>((mx - tx0) / (anim_ppf_ * sc));
            } else {
                anim_rows_scroll_ = std::clamp(anim_rows_scroll_ - wheel * row_h * 2.0f, 0.0f, max_scroll);
            }
        }
        // ---- Right-click context menu ----------------------------------------------------------------------
        const bool rmb_press = input.was_pressed(platform::MouseButton::Right);
        if (!blocked && rmb_press && over_body && mx >= tx0 && !ctx_hover) {
            if (!anim_graph_mode_) { // dope: RMB on an unselected diamond selects it first
                for (const auto& r : rows) {
                    const f32 ry = rows_y + static_cast<f32>(&r - rows.data()) * row_h - anim_rows_scroll_;
                    for (f64 f : r.frames)
                        if (std::abs(mx - f2x(f)) <= dia + 1.0f * sc && std::abs(my - (ry + row_h * 0.5f)) <= dia + 2.0f * sc &&
                            !anim_key_selected(r.guid, r.prop, f)) { anim_keysel_.clear(); anim_keysel_.push_back({r.guid, r.prop, f}); }
                }
            }
            anim_ctx_open_ = true;
            anim_ctx_x_ = std::clamp(mx, px + 4.0f * sc, std::max(px + 4.0f * sc, px + pw - ctx_w - 4.0f * sc));
            anim_ctx_y_ = std::clamp(my, py + 2.0f * sc, std::max(py + 2.0f * sc, py + ph - ctx_h - 4.0f * sc));
        }
        if (anim_ctx_open_) {
            struct CtxItem { const char* label; const char* key; int act; };
            const CtxItem kCols[3][kCtxRows] = { // not static: the view-switch label changes
                {{"Constant", "", 0}, {"Linear", "", 1}, {"Smooth", "", 2}, {"Ease In", "", 3}, {"Ease Out", "", 4},
                 {"Ease In-Out", "", 5}, {"Bounce", "", 6}, {"Elastic", "", 7}, {"Next Mode", "T", 8}},
                {{"Auto Clamped", "", 10}, {"Auto", "", 11}, {"Vector", "", 12}, {"Aligned", "", 13}, {"Free", "", 14},
                 {nullptr, nullptr, -1}, {nullptr, nullptr, -1}, {nullptr, nullptr, -1}, {nullptr, nullptr, -1}},
                {{"Insert Key", "K", 20}, {"Delete Selected", "X", 21}, {"Select All", "A", 22}, {"Deselect All", "Alt+A", 24},
                 {"Jump to Key", "", 25}, {nullptr, nullptr, -1}, {anim_graph_mode_ ? "Dope Sheet" : "Graph Editor", "Ctrl+Tab", 23},
                 {nullptr, nullptr, -1}, {nullptr, nullptr, -1}}};
            static const char* kHeads[3] = {"INTERPOLATION", "HANDLES", "KEYS"};
            // state of the first active key -> check marks
            int cur_ip = -1, cur_h = -1;
            anim_for_active_keys_peek([&](const nova::anim::Keyframe& k) {
                cur_ip = anim_interp_preset_of(k);
                using nova::anim::HandleType;
                switch (k.h_right) {
                case HandleType::AutoClamped: cur_h = 10; break; case HandleType::Auto: cur_h = 11; break;
                case HandleType::Vector: cur_h = 12; break; case HandleType::Aligned: cur_h = 13; break;
                default: cur_h = 14; break;
                }
            });
            const f32 cx = anim_ctx_x_, cy0 = anim_ctx_y_;
            ui.rect_rounded(cx + 3.0f * sc, cy0 + 5.0f * sc, ctx_w, ctx_h, 9.0f * sc, Vec4{0, 0, 0, 0.40f});
            ui.rect_rounded(cx, cy0, ctx_w, ctx_h, 9.0f * sc, T.panel, T.border_strong, 1.0f * sc);
            const bool has_sel = anim_any_active_sel();
            const f32 sfs = std::min(fs, ctx_ih * 0.62f);
            int fired = -1;
            for (int col = 0; col < 3; ++col) {
                const f32 colx = cx + 8.0f * sc + static_cast<f32>(col) * ctx_col_w;
                if (col > 0) ui.rect(colx - 1.0f * sc, cy0 + 8.0f * sc, 1.0f * sc, ctx_h - 16.0f * sc, T.border);
                ui.text(colx + 8.0f * sc, cy0 + 7.0f * sc, kHeads[col], 9.5f * sc, T.muted_text);
                for (int r = 0; r < kCtxRows; ++r) {
                    const CtxItem& it = kCols[col][r];
                    if (it.act < 0) continue;
                    const f32 iy = cy0 + ctx_head + static_cast<f32>(r) * ctx_ih;
                    const bool needs_sel = it.act < 20 || it.act == 21 || it.act == 25;
                    const bool enabled = !needs_sel || has_sel;
                    const bool hov = enabled && mx >= colx && mx <= colx + ctx_col_w - 6.0f * sc && my >= iy && my < iy + ctx_ih;
                    const bool checked = (it.act == cur_ip) || (it.act == cur_h);
                    if (hov) ui.rect_rounded(colx + 2.0f * sc, iy + 1.0f * sc, ctx_col_w - 10.0f * sc, ctx_ih - 2.0f * sc, 5.0f * sc, T.accent);
                    if (checked) ui.circle_filled(colx + 10.0f * sc, iy + ctx_ih * 0.5f, 3.0f * sc, hov ? T.on_accent : T.accent, 10);
                    const Vec4 ink = hov ? T.on_accent : (enabled ? T.text : T.muted_text);
                    ui.text(colx + 20.0f * sc, iy + (ctx_ih - sfs) * 0.5f, it.label, sfs, ink);
                    if (it.key && it.key[0]) {
                        const f32 kw = ui.measure_text(it.key, sfs * 0.9f);
                        ui.text(colx + ctx_col_w - 14.0f * sc - kw, iy + (ctx_ih - sfs * 0.9f) * 0.5f, it.key, sfs * 0.9f,
                                hov ? T.on_accent : T.muted_text);
                    }
                    if (hov && lmb_press_raw) fired = it.act;
                }
            }
            if (fired == 8) { fired = (cur_ip + 1) % 8; }
            if (fired == 24) { anim_keysel_.clear(); anim_gsel_.clear(); anim_ctx_open_ = false; fired = -1; }
            if (fired == 25) {
                f64 jf = 0.0; bool got = false;
                if (anim_graph_mode_ && !anim_gsel_.empty()) { jf = anim_gsel_.front().frame; got = true; }
                else if (!anim_keysel_.empty()) { jf = anim_keysel_.front().frame; got = true; }
                if (got) anim_set_frame(jf);
                anim_ctx_open_ = false; fired = -1;
            }
            if (fired >= 0) {
                using nova::anim::HandleType;
                if (fired <= 7) {
                    push_undo("Keyframe Interpolation");
                    anim_for_active_keys([fired](nova::anim::Keyframe& k) { anim_apply_interp_preset(k, fired); });
                } else if (fired >= 10 && fired <= 14) {
                    static const HandleType kH[5] = {HandleType::AutoClamped, HandleType::Auto, HandleType::Vector,
                                                     HandleType::Aligned, HandleType::Free};
                    const HandleType ht = kH[fired - 10];
                    push_undo("Keyframe Handles");
                    anim_for_active_keys([ht](nova::anim::Keyframe& k) {
                        k.h_left = k.h_right = ht;
                        if (k.interp != nova::anim::Interp::Bezier) k.interp = nova::anim::Interp::Bezier;
                    });
                } else if (fired == 20) {
                    push_undo("Insert Keyframe");
                    anim_key_selection();
                } else if (fired == 21) {
                    push_undo("Delete Keyframes");
                    if (anim_graph_mode_) {
                        for (const auto& r : anim_gsel_)
                            if (auto* c = anim_find_curve(r.guid, r.prop, r.arr)) { const i32 i = c->find_key(r.frame); if (i >= 0) { c->remove_key(i); c->recalc_handles(); } }
                        anim_gsel_.clear();
                        ++anim_lib_.revision; anim_dirty_eval_ = true; scene_dirty = true;
                    } else {
                        for (const auto& k : anim_keysel_) anim_delete_keys_at(k.guid, k.prop, k.frame);
                        anim_keysel_.clear();
                    }
                } else if (fired == 22) {
                    anim_keysel_.clear(); anim_gsel_.clear();
                    for (const auto& r : rows) {
                        if (anim_graph_mode_) {
                            if (r.header) continue;
                            auto* b = anim_lib_.find_binding(r.guid);
                            auto* act = b ? anim_lib_.find_action(b->action_id) : nullptr;
                            if (!act) continue;
                            for (const auto& c : act->curves)
                                if (c.prop_id == static_cast<u32>(r.prop))
                                    for (const auto& k : c.keys) anim_gsel_.push_back({r.guid, c.prop_id, c.array_index, static_cast<f64>(k.co.x)});
                        } else {
                            for (f64 f : r.frames) anim_keysel_.push_back({r.guid, r.prop, f});
                        }
                    }
                } else if (fired == 23) {
                    anim_graph_mode_ = !anim_graph_mode_;
                }
                anim_ctx_open_ = false;
            } else if ((lmb_press_raw && !ctx_hover) || input.was_pressed(platform::Key::Escape) ||
                       (rmb_press && !over_body)) {
                anim_ctx_open_ = false;
            }
        }

        // Delete the selected diamond
        if (anim_graph_mode_ && over_body && !anim_gsel_.empty() && (input.was_pressed(platform::Key::X) || input.was_pressed(platform::Key::Delete))) {
            push_undo("Delete Keyframes");
            for (const auto& r : anim_gsel_)
                if (auto* c = anim_find_curve(r.guid, r.prop, r.arr)) { const i32 i = c->find_key(r.frame); if (i >= 0) { c->remove_key(i); c->recalc_handles(); } }
            anim_gsel_.clear();
            ++anim_lib_.revision; anim_dirty_eval_ = true; scene_dirty = true;
        }
        if (!anim_graph_mode_ && over_body && !anim_keysel_.empty() && (input.was_pressed(platform::Key::X) || input.was_pressed(platform::Key::Delete))) {
            push_undo("Delete Keyframes");
            for (const auto& k : anim_keysel_) anim_delete_keys_at(k.guid, k.prop, k.frame);
            anim_keysel_.clear();
            anim_sel_valid_ = false;
        }
    }
