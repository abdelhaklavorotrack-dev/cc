// =====================================================================================
//  NOVA PRISM Studio :: 26b_actor_graph_canvas.inl
//  Actor Studio > Graph tab: visual node canvas for the Actor Event Graph (Phase C).
//
//   - One Event node per distinct trigger (derived, never stored), wired to one Command node per rule.
//     A rule's Command node position is ActorGraphRule::node_x/node_y (saved in .nova.actor.json).
//   - Canvas: right-drag pans, wheel zooms around the cursor, left-drag moves nodes (dragging an Event
//     node moves its whole group), double-click on empty canvas adds a rule.
//   - Wiring: drag from an Event pin to empty canvas -> new rule (pick the command); onto a Command
//     node -> that rule now listens to this event. Drag from a Command node's input pin onto another
//     Event node -> re-trigger the rule.
//   - Right panel edits the selected rule; Del removes it. Quick Event Simulator pulses the wires.
//   - Same pattern as the Pawn Studio Blueprint canvas (16_ui_pawn_studio.inl).
// =====================================================================================

    struct ActorGraphCanvasState {
        Vec2 pan{0.0f, 0.0f};
        f32 zoom = 1.0f;
        bool panning = false;
        Vec2 pan_anchor{0.0f, 0.0f};
        u32 selected_rule = 0u;
        // Drag: a Command node (drag_rule) or a whole Event group (drag_event).
        u32 drag_rule = 0u;
        gameplay::actor::ActorEvent drag_event = gameplay::actor::ActorEvent::None;
        Vec2 drag_last{0.0f, 0.0f};                       // last mouse position in canvas units
        // Wire being dragged: from an Event output pin (new / re-target) or from a rule's input pin (re-trigger).
        gameplay::actor::ActorEvent wire_from_event = gameplay::actor::ActorEvent::None;
        u32 wire_from_rule = 0u;
        // Picker popup: 1 = event for rule, 2 = command for rule, 3 = event for a new rule at pick_graph_pos,
        // 4 = condition for rule.
        int picker = 0;
        u32 picker_rule = 0u;
        Vec2 picker_screen{0.0f, 0.0f};
        Vec2 pick_graph_pos{0.0f, 0.0f};
        bool pick_auto_place = false;
        // Simulator inputs for rule conditions (health / open / locked, incoming event value).
        gameplay::actor::ActorStateSnapshot sim_state{};
        f32 sim_value = 0.0f;                     // picker 3 from the toolbar: place below existing nodes
        bool layout_checked = false;                      // overlapping (pre-canvas) graphs are laid out once on open
        bool fit_pending = true;                          // frame all nodes on first show
        std::unordered_map<u32, f32> rule_pulse_t{};      // rule id -> ui time it last fired (simulator)
        std::array<f32, static_cast<usize>(gameplay::actor::ActorEvent::Count)> event_pulse_t{};
    } actor_graph_ui_{};

    // A new document is shown in the canvas: lay it out if needed and frame it.
    void reset_actor_graph_canvas() {
        const auto keep_zoom = actor_graph_ui_.zoom;
        actor_graph_ui_ = ActorGraphCanvasState{};
        actor_graph_ui_.zoom = keep_zoom;
    }

    // Commands the Play runtime does not execute yet (see docs/archive/PROJECT_HANDOFF_AND_PLAN.md, Phase C.1).
    [[nodiscard]] static bool actor_command_runs_in_play(gameplay::actor::ActorCommand c) noexcept {
        using gameplay::actor::ActorCommand;
        switch (c) {
            case ActorCommand::SetAnimParam:
                return false;
            default:
                return true;
        }
    }

    // Phase H: commands about the whole game (any target), run by the host's game flow.
    [[nodiscard]] static bool actor_command_is_game_flow(gameplay::actor::ActorCommand c) noexcept {
        using gameplay::actor::ActorCommand;
        return c == ActorCommand::SetCheckpoint || c == ActorCommand::LoadLevel || c == ActorCommand::WinGame ||
               c == ActorCommand::LoseGame || c == ActorCommand::SaveGame || c == ActorCommand::LoadGame;
    }

    // Fires one event through the simulator runtime; records which rules/event to pulse on the canvas.
    void actor_studio_fire_sim_event(gameplay::actor::ActorEvent ev, const renderer::Camera& cam) {
        using namespace gameplay::actor;
        auto& a = actor_studio_.asset;
        std::vector<ActorCommandMessage> out;
        ActorEventMessage em{};
        em.event = ev;
        em.value = actor_graph_ui_.sim_value;
        actor_studio_.sim_runtime.on_event(a.graph, em, 1u, 2u, out, &actor_graph_ui_.sim_state);
        const std::vector<u32> fired = actor_studio_.sim_runtime.last_fired_rules();
        usize blocked = 0;
        for (const auto& r : a.graph.rules) {
            if (r.trigger == ev && (r.condition != ActorCondition::None || r.condition2 != ActorCondition::None) &&
                std::find(fired.begin(), fired.end(), r.id) == fired.end()) ++blocked;
        }
        // Pending delayed commands are reported as such; the simulator does not run a clock.
        std::vector<ActorCommandMessage> ready;
        actor_studio_.sim_runtime.step_delays(1.0e6f, ready);
        if (out.empty() && ready.empty()) {
            actor_studio_.last_test_log = std::string(actor_event_name(ev)) + " -> (no rules)";
        } else {
            actor_studio_.last_test_log = std::string(actor_event_name(ev)) + " -> ";
            bool first = true;
            auto add = [&](const ActorCommandMessage& m, bool delayed) {
                if (!first) actor_studio_.last_test_log += ", ";
                first = false;
                actor_studio_.last_test_log += actor_command_name(m.command);
                if (!m.arg_str.empty()) actor_studio_.last_test_log += "(" + m.arg_str + ")";
                if (m.target_guid == 1u) actor_studio_.last_test_log += " @Wire#1";
                else if (m.target_guid == 2u) actor_studio_.last_test_log += " @Wire#2";
                if (delayed) actor_studio_.last_test_log += " [delayed]";
            };
            for (const auto& m : out) add(m, false);
            for (const auto& m : ready) add(m, true);
        }
        if (blocked > 0u) actor_studio_.last_test_log += std::format("  | {} blocked by condition", blocked);
        actor_graph_ui_.event_pulse_t[static_cast<usize>(ev)] = ui_time_sec_;
        for (u32 id : fired) actor_graph_ui_.rule_pulse_t[id] = ui_time_sec_; // only rules that actually fired
        play_spatial_ping(cam.position, 1.15f);
    }

    void draw_actor_graph_canvas(renderer::UiCtx& uictx, renderer::UiOverlay& ui, const platform::Input& input,
                                 const renderer::Camera& cam, f32 sc, bool lmb_dbl,
                                 f32 x0, f32 body_y, f32 w0, f32 body_h) {
        using namespace gameplay::actor;
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col_smart{0.18f, 0.94f, 0.72f, 1.0f};
        const Vec4 col_audio{0.23f, 0.88f, 0.55f, 1.0f};
        const Vec4 col_ui{0.76f, 0.48f, 1.0f, 1.0f};
        const Vec4 col_cond{0.42f, 0.80f, 1.0f, 1.0f}; // conditions (wire gate badge, If row)
        const Vec4 col_accent = theme.accent;
        const Vec4 col_amber  = theme.warning;
        const Vec4 col_danger = theme.danger;
        const Vec4 col_text   = theme.text;
        const Vec4 col_muted  = theme.muted_text;
        const Vec4 col_border = theme.border;
        const Vec4 col_card   = theme.card;
        auto& g = actor_studio_.asset.graph;
        auto& st = actor_graph_ui_;
        bool changed = false;

        if (!st.layout_checked) {
            st.layout_checked = true;
            if (g.has_overlapping_nodes()) {
                (void)g.auto_layout();
                // Layout of an old file is not an edit: keep the undo baseline and dirty flag as they were.
                actor_studio_.history.reset(serialize_actor_json(actor_studio_.asset));
            }
            st.fit_pending = true;
        }
        if (st.selected_rule != 0u && !g.find_rule(st.selected_rule)) st.selected_rule = 0u;
        // Undo/redo can remove the rule an open picker edits: close it rather than editing nothing.
        if ((st.picker == 1 || st.picker == 2 || st.picker == 4) && !g.find_rule(st.picker_rule)) st.picker = 0;
        // A picker opened this frame must not be closed by the same press (fast click = press+release in one frame).
        const int picker_at_start = st.picker;

        const f32 mx = uictx.mx;
        const f32 my = uictx.my;
        const bool lmb_p = uictx.lmb_press && !uictx.blocked;
        const bool lmb_d = uictx.lmb_down;
        const bool rmb_d = input.is_down(platform::MouseButton::Right);

        // ---- Layout: toolbar | canvas + rule panel | simulator strip ----
        const f32 bar_h = 24.0f * sc;
        const f32 sim_h = 52.0f * sc;
        const f32 panel_w = std::clamp(w0 * 0.30f, 210.0f * sc, 270.0f * sc);
        const f32 can_x = x0;
        const f32 can_y = body_y + bar_h + 6.0f * sc;
        const f32 can_w = std::max(160.0f * sc, w0 - panel_w - 8.0f * sc);
        const f32 can_h = std::max(140.0f * sc, body_h - bar_h - sim_h - 12.0f * sc);
        const f32 pnl_x = can_x + can_w + 8.0f * sc;
        const f32 pnl_w = w0 - can_w - 8.0f * sc;
        const f32 sim_y = can_y + can_h + 6.0f * sc;

        // ---- Node geometry (canvas units) ----
        constexpr f32 kEvW = 196.0f, kEvH = 46.0f;
        constexpr f32 kCmdW = 232.0f, kHdrH = 24.0f, kRowH = 16.0f;
        auto cmd_rows = [&](const ActorGraphRule& r) -> int {
            int n = 1; // target
            if (!r.command_arg_str.empty()) ++n;
            if (std::abs(r.command_arg_num) > 1e-4f) ++n;
            if (r.delay_sec > 0.0f) ++n;
            if (r.condition != ActorCondition::None || r.condition2 != ActorCondition::None) ++n;
            if (r.one_shot || !r.filter_tag.empty()) ++n;
            if (!actor_command_runs_in_play(r.command)) ++n;
            return n;
        };
        auto cmd_h = [&](const ActorGraphRule& r) -> f32 { return kHdrH + static_cast<f32>(cmd_rows(r)) * kRowH + 8.0f; };
        auto event_pos = [&](ActorEvent ev) -> Vec2 {
            f32 min_x = 1e9f, sum_c = 0.0f; int n = 0;
            for (const auto& r : g.rules) {
                if (r.trigger != ev) continue;
                min_x = std::min(min_x, r.node_x);
                sum_c += r.node_y + cmd_h(r) * 0.5f;
                ++n;
            }
            if (n == 0) return {kGraphEventColumnX, 30.0f};
            return {min_x - kGraphEventGap, sum_c / static_cast<f32>(n) - kEvH * 0.5f};
        };

        const std::vector<ActorEvent> triggers = g.triggers_in_use();

        // Position a freshly added rule so it never drags its Event node left/off-canvas and never lands on
        // top of existing nodes. `want` is the requested spot (nullptr = auto: below everything).
        auto place_new_rule = [&](u32 id, ActorEvent ev, const Vec2* want) {
            f32 grp_min_x = 1e9f, all_bottom = -1e9f;
            bool grp = false;
            for (const auto& o : g.rules) {
                if (o.id == id) continue;
                all_bottom = std::max(all_bottom, o.node_y + cmd_h(o));
                if (o.trigger == ev) { grp = true; grp_min_x = std::min(grp_min_x, o.node_x); }
            }
            auto* r = g.find_rule(id);
            if (!r) return;
            const f32 auto_y = all_bottom > -1e8f ? all_bottom + kGraphGroupGap : 30.0f;
            if (grp) {
                // Join the existing group's column: the derived Event node stays where it is.
                r->node_x = want ? std::max(want->x, grp_min_x) : grp_min_x;
            } else {
                r->node_x = want ? std::max(want->x, kGraphEventColumnX + kGraphEventGap) : kGraphCommandColumnX;
            }
            r->node_y = want ? want->y : auto_y;
        };

        // Frame all nodes (Fit button, first show).
        auto fit_view = [&]() {
            if (g.rules.empty()) { st.pan = {0.0f, 0.0f}; st.zoom = 1.0f; return; }
            f32 lo_x = 1e9f, lo_y = 1e9f, hi_x = -1e9f, hi_y = -1e9f;
            for (const auto& r : g.rules) {
                lo_x = std::min(lo_x, r.node_x); lo_y = std::min(lo_y, r.node_y);
                hi_x = std::max(hi_x, r.node_x + kCmdW); hi_y = std::max(hi_y, r.node_y + cmd_h(r));
            }
            for (ActorEvent ev : triggers) {
                const Vec2 p = event_pos(ev);
                lo_x = std::min(lo_x, p.x); lo_y = std::min(lo_y, p.y);
                hi_x = std::max(hi_x, p.x + kEvW); hi_y = std::max(hi_y, p.y + kEvH);
            }
            const f32 pad = 30.0f;
            const f32 bw = (hi_x - lo_x) + pad * 2.0f;
            const f32 bh = (hi_y - lo_y) + pad * 2.0f;
            st.zoom = std::clamp(std::min(can_w / (bw * sc), can_h / (bh * sc)), 0.45f, 1.25f);
            const f32 z = st.zoom * sc;
            st.pan.x = (can_w / z - (hi_x - lo_x)) * 0.5f - lo_x;
            st.pan.y = (can_h / z - (hi_y - lo_y)) * 0.5f - lo_y;
        };
        if (st.fit_pending) { st.fit_pending = false; fit_view(); }

        // ---- Picker popup rect (computed first so the canvas ignores clicks under it) ----
        const bool picking_events = (st.picker == 1 || st.picker == 3);
        const bool picking_conds = st.picker == 4 || st.picker == 5; // 5 = second condition
        const int pick_count = picking_conds ? static_cast<int>(ActorCondition::Count)
                             : (picking_events ? static_cast<int>(ActorEvent::Count) - 1 : static_cast<int>(ActorCommand::Count) - 1);
        const int pick_rows = 14;
        const int pick_cols = (pick_count + pick_rows - 1) / pick_rows;
        const f32 pick_iw = 150.0f * sc, pick_ih = 21.0f * sc;
        const f32 pick_w = static_cast<f32>(pick_cols) * pick_iw + 12.0f * sc;
        const f32 pick_h = static_cast<f32>(std::min(pick_count, pick_rows)) * pick_ih + 30.0f * sc;
        const f32 pick_x = std::clamp(st.picker_screen.x, x0, std::max(x0, x0 + w0 - pick_w));
        const f32 pick_y = std::clamp(st.picker_screen.y, body_y, std::max(body_y, body_y + body_h - pick_h));
        const bool over_picker = st.picker != 0 && uictx.hit_rect(pick_x, pick_y, pick_w, pick_h);
        // Everything under the open picker is inert this frame, so a click on a picker item never also
        // presses the toolbar / rule panel button beneath it.
        const bool saved_blocked = uictx.blocked;
        if (over_picker) uictx.blocked = true;

        // ---- Toolbar ----
        {
            f32 bx = x0;
            if (uictx.button_at(bx, body_y, 118.0f * sc, bar_h, "+ Add Rule", false, col_smart, theme.font_caption,
                                "Add an Event -> Command rule (or double-click / drag from an Event pin)")) {
                st.picker = 3;
                st.picker_screen = {bx, body_y + bar_h + 2.0f * sc};
                st.pick_auto_place = true;
            }
            bx += 124.0f * sc;
            if (uictx.button_at(bx, body_y, 104.0f * sc, bar_h, "Auto Layout", false, col_accent, theme.font_caption,
                                "Group rules by event in two tidy columns")) {
                if (g.auto_layout() > 0u) changed = true;
                fit_view();
            }
            bx += 110.0f * sc;
            if (uictx.button_at(bx, body_y, 56.0f * sc, bar_h, "Fit", false, col_accent, theme.font_caption,
                                "Frame all nodes")) {
                fit_view();
            }
            bx += 64.0f * sc;
            const std::string hint = std::format("{} events | {} rules  |  RMB pan | wheel zoom | drag pins to wire",
                                                 triggers.size(), g.rules.size());
            ui.text(bx, uictx.text_y(body_y, bar_h, theme.font_caption * sc),
                    renderer::ui_fit_label(ui, hint, theme.font_caption * sc, x0 + w0 - bx), theme.font_caption * sc, col_muted);
        }

        // ---- Canvas ----
        ui.rect_rounded(can_x, can_y, can_w, can_h, 6.0f * sc, theme.well, col_border, 1.0f * sc);
        const bool can_hov = uictx.hit_rect(can_x, can_y, can_w, can_h) && !over_picker;
        if (can_hov) bp_canvas_hover_t_ = ui_time_sec_; // Del over the canvas never deletes the scene selection

        if (can_hov && rmb_d) {
            if (!st.panning) { st.panning = true; st.pan_anchor = {mx, my}; }
            else {
                const f32 z = st.zoom * sc;
                st.pan.x += (mx - st.pan_anchor.x) / z;
                st.pan.y += (my - st.pan_anchor.y) / z;
                st.pan_anchor = {mx, my};
            }
        } else {
            st.panning = false;
        }
        if (can_hov && std::abs(input.wheel_delta()) > 1e-4f) {
            // Zoom around the cursor: the canvas point under the mouse stays put.
            const f32 z_old = st.zoom * sc;
            const f32 gx = (mx - can_x) / z_old - st.pan.x;
            const f32 gy = (my - can_y) / z_old - st.pan.y;
            st.zoom = std::clamp(st.zoom + input.wheel_delta() * 0.08f, 0.45f, 1.6f);
            const f32 z_new = st.zoom * sc;
            st.pan.x = (mx - can_x) / z_new - gx;
            st.pan.y = (my - can_y) / z_new - gy;
        }

        const f32 z = st.zoom * sc;
        auto to_screen = [&](f32 gx, f32 gy) -> Vec2 { return {can_x + (gx + st.pan.x) * z, can_y + (gy + st.pan.y) * z}; };
        auto to_graph = [&](f32 sx, f32 sy) -> Vec2 { return {(sx - can_x) / z - st.pan.x, (sy - can_y) / z - st.pan.y}; };
        auto in_rect = [&](f32 px, f32 py, f32 rx, f32 ry, f32 rw, f32 rh) {
            return px >= rx && px <= rx + rw && py >= ry && py <= ry + rh;
        };

        auto command_tint = [&](ActorCommand c) -> Vec4 {
            switch (c) {
                case ActorCommand::Open: case ActorCommand::Close: case ActorCommand::Toggle: case ActorCommand::Lock:
                case ActorCommand::Unlock: case ActorCommand::UnlockAndOpen: case ActorCommand::LockAndClose:
                    return col_smart;
                case ActorCommand::Damage: case ActorCommand::Heal: case ActorCommand::Detonate:
                    return col_danger;
                case ActorCommand::PlaySound: case ActorCommand::StopSound: case ActorCommand::PlayFX:
                    return col_audio;
                case ActorCommand::PlayClip: case ActorCommand::SetAnimParam: case ActorCommand::StartRagdoll:
                case ActorCommand::RecoverRagdoll:
                    return col_accent;
                case ActorCommand::ShowWidget: case ActorCommand::HideWidget: case ActorCommand::SetUiText:
                    return col_ui;
                case ActorCommand::AlertAI: case ActorCommand::SpawnAmbushAI: case ActorCommand::SpawnAI:
                    return Vec4{1.0f, 0.52f, 0.28f, 1.0f};
                case ActorCommand::SetCheckpoint: case ActorCommand::LoadLevel: case ActorCommand::WinGame:
                case ActorCommand::LoseGame: case ActorCommand::SaveGame: case ActorCommand::LoadGame:
                    return Vec4{0.42f, 0.86f, 0.62f, 1.0f}; // game flow (Phase H)
                case ActorCommand::PlayMusic: case ActorCommand::StopMusic:
                    return Vec4{0.62f, 0.56f, 1.0f, 1.0f}; // music (Phase I.1)
                default:
                    return col_amber;
            }
        };
        auto pulse_of = [&](f32 t0) -> f32 {
            if (t0 <= 0.0f) return 0.0f;
            return std::clamp(1.0f - (ui_time_sec_ - t0) / 0.9f, 0.0f, 1.0f);
        };
        auto draw_wire = [&](Vec2 p0, Vec2 p1, const Vec4& col, f32 thick, f32 pulse) {
            const f32 span = std::max(40.0f * sc, std::abs(p1.x - p0.x) * 0.5f);
            const Vec2 c0{p0.x + span, p0.y};
            const Vec2 c1{p1.x - span, p1.y};
            const Vec4 wc = pulse > 0.02f ? renderer::ui_tint(col, Vec4{1.0f, 0.94f, 0.38f, 1.0f}, pulse * 0.85f) : col;
            const f32 t_eff = thick + pulse * 2.2f * sc;
            Vec2 prev = p0;
            constexpr int kSegs = 18;
            for (int s = 1; s <= kSegs; ++s) {
                const f32 t = static_cast<f32>(s) / static_cast<f32>(kSegs);
                const f32 u = 1.0f - t;
                const Vec2 pt{u * u * u * p0.x + 3.0f * u * u * t * c0.x + 3.0f * u * t * t * c1.x + t * t * t * p1.x,
                              u * u * u * p0.y + 3.0f * u * u * t * c0.y + 3.0f * u * t * t * c1.y + t * t * t * p1.y};
                if (pulse > 0.08f) ui.line(prev.x, prev.y, pt.x, pt.y, t_eff + 3.2f * sc, renderer::ui_alpha(wc, pulse * 0.28f));
                ui.line(prev.x, prev.y, pt.x, pt.y, t_eff, wc);
                prev = pt;
            }
        };
        auto event_out_pin = [&](ActorEvent ev) -> Vec2 {
            const Vec2 p = event_pos(ev);
            return to_screen(p.x + kEvW, p.y + kEvH * 0.5f);
        };
        auto rule_in_pin = [&](const ActorGraphRule& r) -> Vec2 { return to_screen(r.node_x, r.node_y + kHdrH * 0.5f); };
        const f32 pin_r = std::max(4.0f * sc, 5.5f * z);
        const f32 pin_hit = std::max(9.0f * sc, 10.0f * z);
        auto near_pt = [&](Vec2 p) { return std::abs(mx - p.x) <= pin_hit && std::abs(my - p.y) <= pin_hit; };

        // ---- Hit testing (topmost first: pins, then nodes) ----
        ActorEvent hov_event_pin = ActorEvent::None, hov_event_node = ActorEvent::None;
        u32 hov_rule_pin = 0u, hov_rule_node = 0u;
        if (can_hov) {
            for (ActorEvent ev : triggers) {
                if (near_pt(event_out_pin(ev))) { hov_event_pin = ev; break; }
            }
            for (auto it = g.rules.rbegin(); it != g.rules.rend() && hov_event_pin == ActorEvent::None; ++it) {
                if (near_pt(rule_in_pin(*it))) { hov_rule_pin = it->id; break; }
            }
            for (auto it = g.rules.rbegin(); it != g.rules.rend(); ++it) {
                const Vec2 tl = to_screen(it->node_x, it->node_y);
                if (in_rect(mx, my, tl.x, tl.y, kCmdW * z, cmd_h(*it) * z)) { hov_rule_node = it->id; break; }
            }
            if (hov_rule_node == 0u) {
                for (ActorEvent ev : triggers) {
                    const Vec2 p = event_pos(ev);
                    const Vec2 tl = to_screen(p.x, p.y);
                    if (in_rect(mx, my, tl.x, tl.y, kEvW * z, kEvH * z)) { hov_event_node = ev; break; }
                }
            }
        }

        // ---- Press: start wire / drag / select ----
        const bool wiring = st.wire_from_event != ActorEvent::None || st.wire_from_rule != 0u;
        if (can_hov && lmb_p && !wiring) {
            if (st.picker != 0) st.picker = 0;
            const Vec2 gm = to_graph(mx, my);
            if (hov_event_pin != ActorEvent::None) {
                st.wire_from_event = hov_event_pin;
            } else if (hov_rule_pin != 0u) {
                st.wire_from_rule = hov_rule_pin;
                st.selected_rule = hov_rule_pin;
            } else if (hov_rule_node != 0u) {
                st.selected_rule = hov_rule_node;
                st.drag_rule = hov_rule_node;
                st.drag_last = gm;
            } else if (hov_event_node != ActorEvent::None) {
                st.drag_event = hov_event_node;
                st.drag_last = gm;
                // Selecting an Event node selects its first rule so the panel shows something useful.
                for (const auto& r : g.rules) if (r.trigger == hov_event_node) { st.selected_rule = r.id; break; }
            } else {
                st.selected_rule = 0u;
                if (lmb_dbl) {
                    st.picker = 3;
                    st.picker_screen = {mx, my};
                    st.pick_graph_pos = {gm.x, gm.y};
                    st.pick_auto_place = false;
                }
            }
        }

        // ---- Drag nodes ----
        if (lmb_d && (st.drag_rule != 0u || st.drag_event != ActorEvent::None)) {
            const Vec2 gm = to_graph(mx, my);
            const f32 dx = gm.x - st.drag_last.x, dy = gm.y - st.drag_last.y;
            if (std::abs(dx) > 1e-4f || std::abs(dy) > 1e-4f) {
                for (auto& r : g.rules) {
                    if (r.id == st.drag_rule || (st.drag_event != ActorEvent::None && r.trigger == st.drag_event)) {
                        r.node_x += dx; r.node_y += dy;
                    }
                }
                st.drag_last = gm;
                changed = true;
            }
        } else if (!lmb_d) {
            st.drag_rule = 0u;
            st.drag_event = ActorEvent::None;
        }

        // ---- Release a wire ----
        if (!lmb_d && wiring) {
            if (st.wire_from_event != ActorEvent::None) {
                const ActorEvent ev = st.wire_from_event;
                u32 target = hov_rule_node != 0u ? hov_rule_node : hov_rule_pin;
                if (target != 0u) {
                    if (auto* r = g.find_rule(target); r && r->trigger != ev) {
                        r->trigger = ev;
                        changed = true;
                        toast(std::format("Rule now listens to {}", actor_event_name(ev)));
                    }
                    st.selected_rule = target;
                } else if (can_hov && hov_event_node == ActorEvent::None) {
                    // Dropped on empty canvas: new rule for this event, then choose its command.
                    const Vec2 gm = to_graph(mx, my);
                    const u32 id = g.add_rule(ev, ActorCommand::PlaySound);
                    const Vec2 want{gm.x, gm.y - kHdrH * 0.5f};
                    place_new_rule(id, ev, &want);
                    st.selected_rule = id;
                    st.picker = 2; st.picker_rule = id; st.picker_screen = {mx, my};
                    changed = true;
                }
            } else if (st.wire_from_rule != 0u) {
                ActorEvent target = hov_event_node != ActorEvent::None ? hov_event_node : hov_event_pin;
                if (target != ActorEvent::None) {
                    if (auto* r = g.find_rule(st.wire_from_rule); r && r->trigger != target) {
                        // Keep the rule beside its new group so the wire stays readable.
                        const Vec2 ep = event_pos(target);
                        r->trigger = target;
                        r->node_x = ep.x + kGraphEventGap;
                        f32 bottom = ep.y;
                        for (const auto& o : g.rules) {
                            if (o.trigger == target && o.id != r->id) bottom = std::max(bottom, o.node_y + kGraphRowStep);
                        }
                        r->node_y = bottom;
                        changed = true;
                        toast(std::format("Rule now listens to {}", actor_event_name(target)));
                    }
                }
            }
            st.wire_from_event = ActorEvent::None;
            st.wire_from_rule = 0u;
        }

        // Del removes the selected rule (only while the mouse is over the canvas and nobody is typing).
        if (can_hov && focused_text_id == 0 && st.selected_rule != 0u && input.was_pressed(platform::Key::Delete)) {
            std::erase_if(g.rules, [&](const ActorGraphRule& r) { return r.id == st.selected_rule; });
            st.selected_rule = 0u;
            changed = true;
        }

        // ---- Draw ----
        ui.push_clip(can_x + 1.0f * sc, can_y + 1.0f * sc, can_w - 2.0f * sc, can_h - 2.0f * sc);
        {
            const f32 step = 28.0f * z;
            if (step >= 9.0f) {
                const f32 ox = std::fmod(st.pan.x * z, step);
                const f32 oy = std::fmod(st.pan.y * z, step);
                const Vec4 gcol = renderer::ui_alpha(col_border, 0.40f);
                for (f32 gx = can_x + (ox < 0.0f ? ox + step : ox); gx < can_x + can_w; gx += step) ui.line(gx, can_y, gx, can_y + can_h, 1.0f, gcol);
                for (f32 gy = can_y + (oy < 0.0f ? oy + step : oy); gy < can_y + can_h; gy += step) ui.line(can_x, gy, can_x + can_w, gy, 1.0f, gcol);
            }
        }
        const f32 fs_hdr = std::max(8.0f * sc, theme.font_label * z);
        const f32 fs_row = std::max(7.5f * sc, theme.font_caption * z);

        // Wires under nodes; delay badge at the wire's middle.
        for (const auto& r : g.rules) {
            const Vec2 p0 = event_out_pin(r.trigger);
            const Vec2 p1 = rule_in_pin(r);
            if (st.wire_from_rule == r.id) continue; // being re-wired: drawn to the mouse below
            const f32 pulse = pulse_of(st.rule_pulse_t.count(r.id) ? st.rule_pulse_t[r.id] : 0.0f);
            const bool sel = r.id == st.selected_rule;
            draw_wire(p0, p1, sel ? col_text : renderer::ui_alpha(col_amber, 0.85f), (sel ? 2.6f : 2.0f) * sc, pulse);
            // Badges on the wire: condition (a small gate node, square corners) then delay (pill).
            std::string cond_txt, delay_txt;
            if (r.condition != ActorCondition::None || r.condition2 != ActorCondition::None) cond_txt = "? " + actor_rule_condition_text(r);
            if (r.delay_sec > 0.0f) delay_txt = std::format("{:.1f}s", r.delay_sec);
            if (!cond_txt.empty() || !delay_txt.empty()) {
                const f32 th = fs_row + 6.0f * sc;
                const f32 cw = cond_txt.empty() ? 0.0f : ui.measure_text(cond_txt, fs_row) + 10.0f * sc;
                const f32 dw = delay_txt.empty() ? 0.0f : ui.measure_text(delay_txt, fs_row) + 10.0f * sc;
                const f32 gap = (cw > 0.0f && dw > 0.0f) ? 4.0f * sc : 0.0f;
                f32 bx = (p0.x + p1.x) * 0.5f - (cw + gap + dw) * 0.5f;
                const f32 by = (p0.y + p1.y) * 0.5f - th * 0.5f;
                if (cw > 0.0f) {
                    ui.rect_rounded(bx, by, cw, th, 2.0f * sc, theme.well, col_cond, 1.0f * sc);
                    ui.text(bx + 5.0f * sc, by + 3.0f * sc, cond_txt, fs_row, col_cond);
                    bx += cw + gap;
                }
                if (dw > 0.0f) {
                    ui.rect_rounded(bx, by, dw, th, th * 0.5f, theme.well, col_amber, 1.0f * sc);
                    ui.text(bx + 5.0f * sc, by + 3.0f * sc, delay_txt, fs_row, col_amber);
                }
            }
        }
        // Live wire.
        if (st.wire_from_event != ActorEvent::None) {
            draw_wire(event_out_pin(st.wire_from_event), {mx, my}, col_smart, 2.4f * sc, 0.7f);
        } else if (st.wire_from_rule != 0u) {
            if (const auto* r = g.find_rule(st.wire_from_rule)) draw_wire({mx, my}, rule_in_pin(*r), col_smart, 2.4f * sc, 0.7f);
        }

        // Event nodes.
        for (ActorEvent ev : triggers) {
            const Vec2 p = event_pos(ev);
            const Vec2 tl = to_screen(p.x, p.y);
            const f32 w = kEvW * z, h = kEvH * z;
            const f32 pulse = pulse_of(st.event_pulse_t[static_cast<usize>(ev)]);
            const bool hov = hov_event_node == ev || st.drag_event == ev;
            const bool drop_target = st.wire_from_rule != 0u && (hov_event_node == ev || hov_event_pin == ev);
            ui.rect_shadow(tl.x, tl.y, w, h, 7.0f * z, 10.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.35f});
            const Vec4 border = drop_target ? col_smart : (pulse > 0.02f ? renderer::ui_tint(col_amber, col_text, pulse) : (hov ? col_amber : col_border));
            ui.rect_rounded(tl.x, tl.y, w, h, 7.0f * z, col_card, border, (drop_target ? 2.0f : 1.0f) * sc);
            ui.rect_rounded(tl.x, tl.y, w, kHdrH * z, 7.0f * z, renderer::ui_tint(col_card, col_amber, 0.30f + pulse * 0.4f));
            ui.text(tl.x + 9.0f * z, tl.y + (kHdrH * z - fs_hdr) * 0.5f, std::string("EVENT  ") + actor_event_name(ev), fs_hdr, col_text);
            int n = 0;
            for (const auto& r : g.rules) if (r.trigger == ev) ++n;
            ui.text(tl.x + 9.0f * z, tl.y + (kHdrH + 4.0f) * z, std::format("{} rule{}", n, n == 1 ? "" : "s"), fs_row, col_muted);
            const Vec2 pin = event_out_pin(ev);
            const bool pin_hov = hov_event_pin == ev || st.wire_from_event == ev;
            ui.circle_filled(pin.x, pin.y, pin_r * (pin_hov ? 1.3f : 1.0f), col_amber, 16);
            ui.circle_outline(pin.x, pin.y, pin_r * (pin_hov ? 1.3f : 1.0f), 1.2f * sc, col_text, 16);
        }

        // Command nodes.
        for (const auto& r : g.rules) {
            const Vec2 tl = to_screen(r.node_x, r.node_y);
            const f32 w = kCmdW * z, h = cmd_h(r) * z;
            const Vec4 tint = command_tint(r.command);
            const f32 pulse = pulse_of(st.rule_pulse_t.count(r.id) ? st.rule_pulse_t[r.id] : 0.0f);
            const bool sel = r.id == st.selected_rule;
            const bool hov = hov_rule_node == r.id;
            const bool drop_target = st.wire_from_event != ActorEvent::None && (hov_rule_node == r.id || hov_rule_pin == r.id);
            ui.rect_shadow(tl.x, tl.y, w, h, 7.0f * z, 10.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.35f});
            const Vec4 border = drop_target ? col_smart : (sel ? col_text : (hov ? tint : col_border));
            ui.rect_rounded(tl.x, tl.y, w, h, 7.0f * z, col_card, border, ((sel || drop_target) ? 2.0f : 1.0f) * sc);
            ui.rect_rounded(tl.x, tl.y, w, kHdrH * z, 7.0f * z, renderer::ui_tint(col_card, tint, 0.32f + pulse * 0.45f));
            // Visual Breakpoint dot (top-right of rule header; click in Rule panel or right here!)
            const u64 bp_scope = (actor_studio_.bound_entity_idx >= 0 &&
                                  actor_studio_.bound_entity_idx < static_cast<int>(entities.size()))
                                     ? entities[static_cast<usize>(actor_studio_.bound_entity_idx)].guid : 0u;
            const bool has_bp = actor_runtime_.has_breakpoint(bp_scope, r.id);
            const f32 bp_r = 4.6f * z;
            const f32 bp_cx = tl.x + w - 11.0f * z;
            const f32 bp_cy = tl.y + kHdrH * z * 0.5f;
            if (has_bp) {
                ui.circle_filled(bp_cx, bp_cy, bp_r, Vec4{0.96f, 0.24f, 0.28f, 1.0f}, 12);
                ui.circle_outline(bp_cx, bp_cy, bp_r, 1.0f * sc, col_text, 12);
            } else if (hov || sel) {
                ui.circle_outline(bp_cx, bp_cy, bp_r * 0.85f, 1.0f * sc, renderer::ui_alpha(Vec4{0.96f, 0.30f, 0.34f, 1.0f}, 0.65f), 12);
            }
            if (!uictx.blocked && uictx.lmb_press &&
                std::hypot(uictx.mx - bp_cx, uictx.my - bp_cy) <= std::max(8.0f * sc, bp_r * 1.8f)) {
                actor_runtime_.set_breakpoint(bp_scope, r.id, !has_bp);
                toast(!has_bp ? std::format("Breakpoint ARMED on Rule #{}", r.id)
                              : std::format("Breakpoint REMOVED on Rule #{}", r.id));
            }
            ui.text(tl.x + 14.0f * z, tl.y + (kHdrH * z - fs_hdr) * 0.5f,
                    renderer::ui_fit_label(ui, actor_command_name(r.command), fs_hdr, w - 34.0f * z), fs_hdr, col_text);
            f32 ry = tl.y + (kHdrH + 3.0f) * z;
            auto row = [&](const std::string& s, const Vec4& c) {
                ui.text(tl.x + 14.0f * z, ry, renderer::ui_fit_label(ui, s, fs_row, w - 22.0f * z), fs_row, c);
                ry += kRowH * z;
            };
            row(r.target_slot == 0 ? "Target: Self"
                : r.target_slot == 1 ? "Target: Wire #1"
                : r.target_slot == 2 ? "Target: Wire #2" : "Target: Player", col_muted);
            if (!r.command_arg_str.empty()) {
                row("Arg: " + r.command_arg_str + (r.command == ActorCommand::StartTimer && r.timer_repeat ? " (repeat)" : ""), col_text);
            }
            if (std::abs(r.command_arg_num) > 1e-4f) row(std::format("Value: {:.2f}", r.command_arg_num), col_text);
            if (r.condition != ActorCondition::None || r.condition2 != ActorCondition::None) row("If " + actor_rule_condition_text(r), col_cond);
            if (r.delay_sec > 0.0f) row(std::format("After {:.1f} s", r.delay_sec), col_amber);
            if (r.one_shot || !r.filter_tag.empty()) {
                std::string s = r.one_shot ? "Once per Play" : "";
                if (!r.filter_tag.empty()) s += (s.empty() ? "" : "  |  ") + std::string("Tag = ") + r.filter_tag;
                row(s, col_accent);
            }
            if (!actor_command_runs_in_play(r.command)) row("Preview only (not run in Play yet)", renderer::ui_alpha(col_muted, 0.8f));
            const Vec2 pin = rule_in_pin(r);
            const bool pin_hov = hov_rule_pin == r.id || st.wire_from_rule == r.id;
            ui.circle_filled(pin.x, pin.y, pin_r * (pin_hov ? 1.3f : 1.0f), col_amber, 16);
            ui.circle_outline(pin.x, pin.y, pin_r * (pin_hov ? 1.3f : 1.0f), 1.2f * sc, col_text, 16);
        }

        if (g.rules.empty()) {
            const std::string msg = "No rules yet - double-click the canvas or press + Add Rule";
            const f32 fs = theme.font_body * sc;
            ui.text(can_x + (can_w - ui.measure_text(msg, fs)) * 0.5f, can_y + can_h * 0.45f, msg, fs, col_muted);
        }
        ui.pop_clip();

        // ---- Rule panel (selected rule) ----
        ui.rect_rounded(pnl_x, can_y, pnl_w, can_h, 6.0f * sc, renderer::ui_alpha(theme.well, 0.92f), col_border, 1.0f * sc);
        {
            const f32 saved_x = uictx.x, saved_w = uictx.w, saved_y = uictx.y;
            uictx.x = pnl_x + 10.0f * sc;
            uictx.w = pnl_w - 20.0f * sc;
            uictx.y = can_y + 10.0f * sc;
            ActorGraphRule* r = g.find_rule(st.selected_rule);
            if (!r) {
                ui.text(uictx.x, uictx.y, "RULE", theme.font_caption * sc, col_muted);
                uictx.y += 20.0f * sc;
                ui.text(uictx.x, uictx.y, "Select a node on the canvas.", theme.font_body * sc, col_muted);
            } else {
                ui.text(uictx.x, uictx.y, std::format("RULE #{}", r->id), theme.font_caption * sc, col_muted);
                uictx.y += 18.0f * sc;
                const f32 bw = uictx.w;
                ui.text(uictx.x, uictx.y + 4.0f * sc, "When", theme.font_caption * sc, col_muted);
                if (uictx.button_at(uictx.x + 46.0f * sc, uictx.y, bw - 46.0f * sc, 23.0f * sc, actor_event_name(r->trigger),
                                    true, col_amber, theme.font_caption)) {
                    st.picker = 1; st.picker_rule = r->id; st.picker_screen = {uictx.x - 60.0f * sc, uictx.y + 26.0f * sc};
                }
                uictx.y += 28.0f * sc;
                ui.text(uictx.x, uictx.y + 4.0f * sc, "Do", theme.font_caption * sc, col_muted);
                if (uictx.button_at(uictx.x + 46.0f * sc, uictx.y, bw - 46.0f * sc, 23.0f * sc, actor_command_name(r->command),
                                    true, command_tint(r->command), theme.font_caption)) {
                    st.picker = 2; st.picker_rule = r->id; st.picker_screen = {uictx.x - 160.0f * sc, uictx.y + 26.0f * sc};
                }
                uictx.y += 30.0f * sc;
                const int seg = uictx.segmented_row({"Self", "Wire #1", "Wire #2", "Player"}, r->target_slot, col_accent);
                if (seg >= 0 && seg != r->target_slot) { r->target_slot = static_cast<u8>(seg); changed = true; }
                if (r->target_slot == gameplay::actor::kTargetSlotPlayer) {
                    ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, "Player: Damage, Heal, Impulse, Teleport, Spawn Actor, Play Sound (hurt, jump...), Play FX, Emit Signal",
                                                                     9.2f * sc, bw), 9.2f * sc, col_muted);
                    uictx.y += 16.0f * sc;
                }
                ui.text(uictx.x, uictx.y + 4.0f * sc, "If", theme.font_caption * sc, col_muted);
                if (uictx.button_at(uictx.x + 46.0f * sc, uictx.y, bw - 46.0f * sc, 23.0f * sc, actor_condition_label(r->condition),
                                    r->condition != ActorCondition::None, col_cond, theme.font_caption,
                                    "Only fire when this is true (health, open / locked, event value, chance)")) {
                    st.picker = 4; st.picker_rule = r->id; st.picker_screen = {uictx.x - 10.0f * sc, uictx.y + 26.0f * sc};
                }
                uictx.y += 28.0f * sc;
                if (actor_condition_uses_var(r->condition)) {
                    ui.text(uictx.x, uictx.y + 4.0f * sc, "Var", theme.font_caption * sc, col_muted);
                    changed |= uictx.text_input_box(8613u, uictx.x + 46.0f * sc, uictx.y, bw - 46.0f * sc, 23.0f * sc,
                                                    r->condition_var, "level variable, e.g. keys", input, focused_text_id,
                                                    false, nullptr, ui_time_sec_);
                    uictx.y += 29.0f * sc;
                    changed |= uictx.property_slider(8612u, "Compare to", r->condition_value, -100.0f, 100.0f, col_cond, "%.1f");
                } else if (actor_condition_uses_value(r->condition)) {
                    const bool pct = r->condition != ActorCondition::ValueAbove && r->condition != ActorCondition::ValueBelow;
                    changed |= uictx.property_slider(8612u, pct ? "Percent" : "Threshold", r->condition_value, 0.0f,
                                                     pct ? 100.0f : 200.0f, col_cond, pct ? "%.0f %%" : "%.1f");
                }
                // Second condition, joined to the first with AND / OR (shown once the first one is set).
                if (r->condition != ActorCondition::None) {
                    ui.text(uictx.x, uictx.y + 4.0f * sc, "If 2", theme.font_caption * sc, col_muted);
                    if (uictx.button_at(uictx.x + 46.0f * sc, uictx.y, bw - 46.0f * sc, 23.0f * sc,
                                        r->condition2 == ActorCondition::None ? "+ Second condition" : actor_condition_label(r->condition2),
                                        r->condition2 != ActorCondition::None, col_cond, theme.font_caption,
                                        "A second condition: both must pass (AND) or either one (OR)")) {
                        st.picker = 5; st.picker_rule = r->id; st.picker_screen = {uictx.x - 10.0f * sc, uictx.y + 26.0f * sc};
                    }
                    uictx.y += 28.0f * sc;
                    if (r->condition2 != ActorCondition::None) {
                        const int jo = uictx.segmented_row({"AND", "OR"}, r->condition_or ? 1 : 0, col_cond);
                        if (jo >= 0 && (jo == 1) != r->condition_or) { r->condition_or = jo == 1; changed = true; }
                        if (actor_condition_uses_var(r->condition2)) {
                            ui.text(uictx.x, uictx.y + 4.0f * sc, "Var 2", theme.font_caption * sc, col_muted);
                            changed |= uictx.text_input_box(8615u, uictx.x + 46.0f * sc, uictx.y, bw - 46.0f * sc, 23.0f * sc,
                                                            r->condition2_var, "level variable, e.g. keys", input, focused_text_id,
                                                            false, nullptr, ui_time_sec_);
                            uictx.y += 29.0f * sc;
                            changed |= uictx.property_slider(8614u, "Compare 2 to", r->condition2_value, -100.0f, 100.0f, col_cond, "%.1f");
                        } else if (actor_condition_uses_value(r->condition2)) {
                            const bool pct2 = r->condition2 != ActorCondition::ValueAbove && r->condition2 != ActorCondition::ValueBelow;
                            changed |= uictx.property_slider(8614u, pct2 ? "Percent 2" : "Threshold 2", r->condition2_value, 0.0f,
                                                             pct2 ? 100.0f : 200.0f, col_cond, pct2 ? "%.0f %%" : "%.1f");
                        }
                    }
                }
                changed |= uictx.property_slider(8610u, "Delay", r->delay_sec, 0.0f, 10.0f, col_amber, "%.1f s");
                if (r->delay_sec < 0.05f && r->delay_sec != 0.0f) { r->delay_sec = 0.0f; }
                const bool is_var_cmd = r->command == ActorCommand::SetVar || r->command == ActorCommand::AddVar;
                const bool is_timer_cmd = r->command == ActorCommand::StartTimer || r->command == ActorCommand::StopTimer;
                if (is_var_cmd) {
                    changed |= uictx.property_slider(8611u, r->command == ActorCommand::AddVar ? "Add" : "Set to",
                                                     r->command_arg_num, -100.0f, 100.0f, col_accent, "%.1f");
                } else if (r->command == ActorCommand::StartTimer) {
                    changed |= uictx.property_slider(8611u, "Seconds", r->command_arg_num, 0.0f, 120.0f, col_accent, "%.2f s");
                } else if (r->command == ActorCommand::PlayMusic || r->command == ActorCommand::StopMusic) {
                    changed |= uictx.property_slider(8611u, "Fade (0 = 1.5 s)", r->command_arg_num, 0.0f, 10.0f, col_accent, "%.1f s");
                } else if (r->command != ActorCommand::StopTimer && r->command != ActorCommand::Teleport &&
                           r->command != ActorCommand::Destroy && r->command != ActorCommand::SpawnActor &&
                           !actor_command_is_game_flow(r->command)) {
                    changed |= uictx.property_slider(8611u, "Value", r->command_arg_num, 0.0f, 200.0f, col_accent, "%.1f");
                }
                ui.text(uictx.x, uictx.y + 4.0f * sc, is_var_cmd ? "Var" : (is_timer_cmd ? "Timer" : "Arg"),
                        theme.font_caption * sc, col_muted);
                changed |= uictx.text_input_box(8601u, uictx.x + 46.0f * sc, uictx.y, bw - 46.0f * sc, 23.0f * sc,
                                                r->command_arg_str,
                                                is_var_cmd ? "variable name, e.g. keys"
                                                : r->command == ActorCommand::StopTimer ? "timer name (empty = all)"
                                                : is_timer_cmd ? "timer name, e.g. fuse"
                                                : r->command == ActorCommand::Teleport ? "destination actor name (empty = sender)"
                                                : r->command == ActorCommand::SpawnActor ? "name of the actor to copy"
                                                : r->command == ActorCommand::RunLua ? "Lua function: fn or fn:text"
                                                : r->command == ActorCommand::SetCheckpoint ? "checkpoint actor name (empty = sender)"
                                                : r->command == ActorCommand::LoadLevel ? "scene, e.g. Level2"
                                                : (r->command == ActorCommand::WinGame || r->command == ActorCommand::LoseGame) ? "message on the end screen"
                                                : (r->command == ActorCommand::SaveGame || r->command == ActorCommand::LoadGame) ? "save slot (empty = auto)"
                                                : r->command == ActorCommand::PlayMusic ? "music .wav/.ogg (empty = level music)"
                                                : r->command == ActorCommand::StopMusic ? "(not used)"
                                                : "slot / clip / signal...",
                                                input, focused_text_id, false, nullptr, ui_time_sec_);
                uictx.y += 29.0f * sc;
                if (r->command == ActorCommand::StartTimer) {
                    changed |= uictx.toggle_row("Repeat", r->timer_repeat, col_accent);
                    ui.text(uictx.x, uictx.y, "Fires On Timer (Tag = timer name) on the target.", theme.font_caption * sc, col_muted);
                    uictx.y += 18.0f * sc;
                } else if (is_var_cmd) {
                    ui.text(uictx.x, uictx.y, "Every actor gets On Var Changed (Tag = variable name).", theme.font_caption * sc, col_muted);
                    uictx.y += 18.0f * sc;
                } else if (r->command == ActorCommand::SpawnActor) {
                    ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, "Copies that actor to the target's spot; the copy gets On Spawn.",
                                                                     theme.font_caption * sc, bw), theme.font_caption * sc, col_muted);
                    uictx.y += 18.0f * sc;
                } else if (r->command == ActorCommand::RunLua) {
                    ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, "Calls fn(self, text or Value) in the target's Lua script.",
                                                                     theme.font_caption * sc, bw), theme.font_caption * sc, col_muted);
                    uictx.y += 18.0f * sc;
                } else if (r->command == ActorCommand::Destroy) {
                    ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, "Removes the target until Play stops.",
                                                                     theme.font_caption * sc, bw), theme.font_caption * sc, col_muted);
                    uictx.y += 18.0f * sc;
                } else if (r->command == ActorCommand::PlayMusic || r->command == ActorCommand::StopMusic) {
                    ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, r->command == ActorCommand::PlayMusic
                                                                         ? "Loops it on the Music bus, crossfading from the current track."
                                                                         : "Fades the music out.",
                                                                     theme.font_caption * sc, bw), theme.font_caption * sc, col_muted);
                    uictx.y += 18.0f * sc;
                } else if (actor_command_is_game_flow(r->command)) {
                    const char* help = r->command == ActorCommand::SetCheckpoint ? "The player respawns there after dying."
                                     : r->command == ActorCommand::LoadLevel ? "Loads that scene; level variables carry over."
                                     : r->command == ActorCommand::WinGame ? "Ends the game: Victory screen."
                                     : r->command == ActorCommand::LoseGame ? "Ends the game: Game Over screen."
                                     : r->command == ActorCommand::SaveGame ? "Saves level, player, variables, removed actors."
                                     : "Loads that save (its level, player and variables).";
                    ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, help, theme.font_caption * sc, bw),
                            theme.font_caption * sc, col_muted);
                    uictx.y += 18.0f * sc;
                }
                ui.text(uictx.x, uictx.y + 4.0f * sc, "Tag", theme.font_caption * sc, col_muted);
                changed |= uictx.text_input_box(8602u, uictx.x + 46.0f * sc, uictx.y, bw - 46.0f * sc, 23.0f * sc,
                                                r->filter_tag, "only if event tag = ...", input, focused_text_id,
                                                false, nullptr, ui_time_sec_);
                uictx.y += 29.0f * sc;
                changed |= uictx.toggle_row("Once per Play", r->one_shot, col_accent);
                {
                    const u64 bp_scope = (actor_studio_.bound_entity_idx >= 0 &&
                                          actor_studio_.bound_entity_idx < static_cast<int>(entities.size()))
                                             ? entities[static_cast<usize>(actor_studio_.bound_entity_idx)].guid : 0u;
                    bool bp_on = actor_runtime_.has_breakpoint(bp_scope, r->id);
                    if (uictx.toggle_row("Breakpoint (Pause Play)", bp_on, Vec4{0.96f, 0.28f, 0.32f, 1.0f})) {
                        actor_runtime_.set_breakpoint(bp_scope, r->id, bp_on);
                        toast(bp_on ? std::format("Breakpoint ARMED on Rule #{}", r->id)
                                    : std::format("Breakpoint REMOVED on Rule #{}", r->id));
                    }
                }
                if (!actor_command_runs_in_play(r->command)) {
                    ui.text(uictx.x, uictx.y, "Preview only: Play does not run this", theme.font_caption * sc, col_muted);
                    uictx.y += 16.0f * sc;
                    ui.text(uictx.x, uictx.y, "command yet (Phase D / E).", theme.font_caption * sc, col_muted);
                    uictx.y += 20.0f * sc;
                }
                const f32 hb = (bw - 6.0f * sc) * 0.5f;
                if (uictx.button_at(uictx.x, uictx.y, hb, 23.0f * sc, "Duplicate", false, col_accent, theme.font_caption)) {
                    const ActorGraphRule copy = *r;
                    const u32 id = g.add_rule(copy.trigger, copy.command, copy.command_arg_str, copy.command_arg_num,
                                              copy.delay_sec, copy.target_slot, copy.one_shot);
                    if (auto* nr = g.find_rule(id)) {
                        nr->filter_tag = copy.filter_tag;
                        nr->condition = copy.condition;
                        nr->condition_value = copy.condition_value;
                        nr->condition_var = copy.condition_var;
                        nr->condition2 = copy.condition2;
                        nr->condition2_value = copy.condition2_value;
                        nr->condition2_var = copy.condition2_var;
                        nr->condition_or = copy.condition_or;
                        nr->timer_repeat = copy.timer_repeat;
                        nr->node_x = copy.node_x + 24.0f;
                        nr->node_y = copy.node_y + 24.0f;
                    }
                    st.selected_rule = id;
                    changed = true; // `r` may dangle now (add_rule can reallocate): not used below
                }
                if (uictx.button_at(uictx.x + hb + 6.0f * sc, uictx.y, hb, 23.0f * sc, "Delete", false, col_danger, theme.font_caption,
                                    "Delete this rule (Del over the canvas)")) {
                    const u32 id = st.selected_rule;
                    std::erase_if(g.rules, [&](const ActorGraphRule& o) { return o.id == id; });
                    st.selected_rule = 0u;
                    changed = true;
                }
            }
            uictx.x = saved_x; uictx.w = saved_w; uictx.y = saved_y;
        }

        // ---- Quick Event Simulator strip: one button per event used by this graph ----
        {
            ui.text(x0, sim_y, "SIMULATE", theme.font_caption * sc, col_muted);
            f32 bx = x0 + 70.0f * sc;
            const f32 by = sim_y - 4.0f * sc;
            // Simulated actor state, shown only when a rule has a condition: click to cycle / toggle.
            f32 state_x = x0 + w0 - 70.0f * sc; // left edge of the state controls (Reset sits at the far right)
            bool any_cond = false;
            for (const auto& r : g.rules) any_cond |= r.condition != ActorCondition::None || r.condition2 != ActorCondition::None;
            if (any_cond) {
                auto& ss = st.sim_state;
                const std::string hp = std::format("HP {:.0f}%", ss.health_frac * 100.0f);
                const std::string val = std::format("Value {:g}", st.sim_value);
                const f32 w_hp = ui.measure_text(hp, theme.font_caption * sc) + 16.0f * sc;
                const f32 w_val = ui.measure_text(val, theme.font_caption * sc) + 16.0f * sc;
                const f32 w_open = 58.0f * sc, w_lock = 62.0f * sc;
                state_x -= w_hp + w_val + w_open + w_lock + 4.0f * 5.0f * sc;
                f32 sx = state_x;
                if (uictx.button_at(sx, by, w_hp, 22.0f * sc, hp, ss.health_frac < 0.999f, col_cond, theme.font_caption,
                                    "Simulated health for Health conditions: 100 / 50 / 20 / 0 %")) {
                    ss.health_frac = ss.health_frac > 0.75f ? 0.5f : (ss.health_frac > 0.35f ? 0.2f : (ss.health_frac > 0.1f ? 0.0f : 1.0f));
                }
                sx += w_hp + 4.0f * sc;
                if (uictx.button_at(sx, by, w_open, 22.0f * sc, ss.is_open ? "Open" : "Closed", ss.is_open, col_cond, theme.font_caption,
                                    "Simulated door state for Is Open / Is Closed")) {
                    ss.is_open = !ss.is_open;
                }
                sx += w_open + 4.0f * sc;
                if (uictx.button_at(sx, by, w_lock, 22.0f * sc, ss.is_locked ? "Locked" : "Unlocked", ss.is_locked, col_cond, theme.font_caption,
                                    "Simulated lock state for Is Locked / Is Unlocked")) {
                    ss.is_locked = !ss.is_locked;
                }
                sx += w_lock + 4.0f * sc;
                if (uictx.button_at(sx, by, w_val, 22.0f * sc, val, st.sim_value > 0.0f, col_cond, theme.font_caption,
                                    "Event value sent with simulated events (Value > / Value < conditions): 0 / 10 / 25 / 50 / 100")) {
                    const f32 steps[] = {0.0f, 10.0f, 25.0f, 50.0f, 100.0f};
                    usize k = 0;
                    while (k < 5u && steps[k] <= st.sim_value + 1e-3f) ++k;
                    st.sim_value = k < 5u ? steps[k] : 0.0f;
                }
            }
            for (ActorEvent ev : triggers) {
                const char* nm = actor_event_name(ev);
                const f32 bw = ui.measure_text(nm, theme.font_caption * sc) + 18.0f * sc;
                if (bx + bw > state_x - 6.0f * sc) break;
                if (uictx.button_at(bx, by, bw, 22.0f * sc, nm, false, col_amber, theme.font_caption)) {
                    actor_studio_fire_sim_event(ev, cam);
                }
                bx += bw + 5.0f * sc;
            }
            if (uictx.button_at(x0 + w0 - 64.0f * sc, by, 64.0f * sc, 22.0f * sc, "Reset", false, col_muted, theme.font_caption,
                                "Forget one-shot rules that already fired")) {
                actor_studio_.sim_runtime.reset();
                actor_studio_.last_test_log.clear();
            }
            if (!actor_studio_.last_test_log.empty()) {
                ui.text(x0, sim_y + 22.0f * sc,
                        renderer::ui_fit_label(ui, actor_studio_.last_test_log, theme.font_caption * sc, w0),
                        theme.font_caption * sc, col_smart);
            }
        }

        uictx.blocked = saved_blocked;

        // ---- Picker popup (drawn last, on top) ----
        if (st.picker != 0) {
            ui.rect_shadow(pick_x, pick_y, pick_w, pick_h, 8.0f * sc, 16.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.5f});
            ui.rect_rounded(pick_x, pick_y, pick_w, pick_h, 8.0f * sc, col_card, col_border, 1.0f * sc);
            const char* title = st.picker == 2 ? "DO (COMMAND)"
                              : (st.picker == 3 ? "NEW RULE: WHEN (EVENT)"
                              : (st.picker == 4 ? "IF (CONDITION)" : (st.picker == 5 ? "IF 2 (AND / OR)" : "WHEN (EVENT)")));
            ui.text(pick_x + 8.0f * sc, pick_y + 7.0f * sc, title, theme.font_caption * sc, col_muted);
            int chosen = -1;
            for (int i = 0; i < pick_count; ++i) {
                const int col = i / pick_rows, rw = i % pick_rows;
                const f32 ix = pick_x + 6.0f * sc + static_cast<f32>(col) * pick_iw;
                const f32 iy = pick_y + 24.0f * sc + static_cast<f32>(rw) * pick_ih;
                const char* nm = picking_conds ? actor_condition_label(static_cast<ActorCondition>(i))
                               : (picking_events ? actor_event_name(static_cast<ActorEvent>(i + 1))
                                                 : actor_command_name(static_cast<ActorCommand>(i + 1)));
                const Vec4 tint = picking_conds ? col_cond
                                : (picking_events ? col_amber : command_tint(static_cast<ActorCommand>(i + 1)));
                bool cur = false;
                if (const auto* r = g.find_rule(st.picker_rule); r && st.picker != 3) {
                    if (picking_conds) cur = static_cast<int>(st.picker == 5 ? r->condition2 : r->condition) == i;
                    else cur = picking_events ? (static_cast<int>(r->trigger) == i + 1) : (static_cast<int>(r->command) == i + 1);
                }
                if (uictx.button_at(ix, iy, pick_iw - 4.0f * sc, pick_ih - 2.0f * sc, nm, cur, tint, theme.font_caption)) chosen = i + 1;
            }
            if (chosen > 0) {
                if (st.picker == 3) {
                    const u32 id = g.add_rule(static_cast<ActorEvent>(chosen), ActorCommand::PlaySound);
                    place_new_rule(id, static_cast<ActorEvent>(chosen), st.pick_auto_place ? nullptr : &st.pick_graph_pos);
                    if (st.pick_auto_place) {
                        // Bring the new node into view.
                        if (const auto* r = g.find_rule(id)) {
                            const f32 zs = st.zoom * sc;
                            st.pan.y = (can_h * 0.5f) / zs - (r->node_y + kHdrH);
                        }
                    }
                    st.selected_rule = id;
                    // Then choose what it does.
                    st.picker = 2; st.picker_rule = id;
                } else if (auto* r = g.find_rule(st.picker_rule)) {
                    if (st.picker == 1) r->trigger = static_cast<ActorEvent>(chosen);
                    else if (st.picker == 4 || st.picker == 5) {
                        const auto c = static_cast<ActorCondition>(chosen - 1); // item i = condition i ("Always" first)
                        ActorCondition& rc = st.picker == 5 ? r->condition2 : r->condition;
                        f32& rv = st.picker == 5 ? r->condition2_value : r->condition_value;
                        if (c != rc) {
                            rc = c;
                            // Sensible starting thresholds.
                            if (c == ActorCondition::HealthBelow || c == ActorCondition::HealthAbove) rv = 50.0f;
                            else if (c == ActorCondition::Chance) rv = 50.0f;
                            else if (c == ActorCondition::ValueAbove || c == ActorCondition::ValueBelow) rv = 10.0f;
                            else rv = 0.0f;
                        }
                        // "Always" as the first condition drops the second one too.
                        if (st.picker == 4 && c == ActorCondition::None) {
                            r->condition2 = ActorCondition::None;
                            r->condition2_value = 0.0f;
                            r->condition2_var.clear();
                            r->condition_or = false;
                        }
                    }
                    else r->command = static_cast<ActorCommand>(chosen);
                    st.picker = 0;
                } else {
                    st.picker = 0;
                }
                changed = true;
            } else if ((picker_at_start != 0 && lmb_p && !over_picker && !can_hov) ||
                       input.was_pressed(platform::Key::Escape)) {
                st.picker = 0;
            }
        }

        if (changed) actor_studio_.dirty = true;
    }
