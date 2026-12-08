// =====================================================================================
//  NOVA PRISM Studio :: 26d_level_wiring.inl
//  Level Wiring window (Phase C.6): the scene's Event Wiring as a node canvas, replacing the Inspector drawer.
//
//   - One node per Smart Actor and Point Light, placed like a top-down map of the level (world X right,
//     Z down), then pushed apart so none overlap. Positions are view-only (Map Layout rebuilds them).
//   - Drag from a sender's output pin onto another node: it becomes Target #1 (or #2 when #1 is taken).
//   - A wire shows the sender's Signal Action / Delay. Click it to edit it in the side panel; Del removes it.
//     Action, Delay and One-Shot belong to the sender (CraftEntity::smart link fields, unchanged data model),
//     so both wires of one sender share them.
//   - Click a node to select that actor in the scene.
// =====================================================================================

    struct LevelWiringState {
        Vec2 pan{0.0f, 0.0f};
        f32 zoom = 1.0f;
        bool panning = false;
        Vec2 pan_anchor{0.0f, 0.0f};
        bool fit_pending = true;
        std::unordered_map<u64, Vec2> node_pos{}; // entity guid -> canvas units (top-left of the node)
        usize layout_nodes = 0u;                  // node count the layout was built for
        u64 sel_node = 0u;                        // selected node (entity guid)
        u64 wire_sender = 0u;                     // selected wire: sender guid + slot (0 = #1, 1 = #2)
        int wire_slot = -1;
        u64 drag_node = 0u;
        Vec2 drag_last{0.0f, 0.0f};
        u64 link_from = 0u;                       // sender whose new wire is being dragged
    } level_wiring_{};

    static constexpr f32 kLwNodeW = 176.0f, kLwNodeH = 46.0f;

    [[nodiscard]] static bool level_wiring_shows(const CraftEntity& e) noexcept {
        return !e.is_static_village && (e.smart->enabled || e.kind == EntityKind::PointLight);
    }

    void open_level_wiring(bool dock_split = false) {
        win_level_wiring_.open = true;
        win_level_wiring_.minimized = false;
        win_level_wiring_.z_order = ++floating_z_counter_;
        level_wiring_.fit_pending = true;
        if (dock_split) dock_window_as_tab(14, true);
    }

    // Top-down map of the nodes, then a few separation passes so boxes never overlap.
    void level_wiring_layout(const std::vector<int>& nodes) {
        auto& st = level_wiring_;
        st.node_pos.clear();
        st.layout_nodes = nodes.size();
        if (nodes.empty()) return;
        f32 lo_x = 1e9f, lo_z = 1e9f, hi_x = -1e9f, hi_z = -1e9f;
        for (int i : nodes) {
            const Vec3 p = entities[static_cast<usize>(i)].world_center();
            lo_x = std::min(lo_x, p.x); hi_x = std::max(hi_x, p.x);
            lo_z = std::min(lo_z, p.z); hi_z = std::max(hi_z, p.z);
        }
        const f32 span = std::max({hi_x - lo_x, hi_z - lo_z, 1.0f});
        const f32 target = std::max(520.0f, std::sqrt(static_cast<f32>(nodes.size())) * 300.0f);
        const f32 s = target / span;
        std::vector<std::pair<u64, Vec2>> pos;
        pos.reserve(nodes.size());
        for (int i : nodes) {
            const CraftEntity& e = entities[static_cast<usize>(i)];
            const Vec3 p = e.world_center();
            pos.emplace_back(e.guid, Vec2{(p.x - lo_x) * s, (p.z - lo_z) * s});
        }
        const f32 gx = kLwNodeW + 28.0f, gy = kLwNodeH + 22.0f;
        for (int it = 0; it < 60; ++it) {
            bool moved = false;
            for (usize a = 0; a < pos.size(); ++a) {
                for (usize b = a + 1u; b < pos.size(); ++b) {
                    Vec2& pa = pos[a].second;
                    Vec2& pb = pos[b].second;
                    const f32 dx = pb.x - pa.x, dy = pb.y - pa.y;
                    const f32 ox = gx - std::abs(dx), oy = gy - std::abs(dy);
                    if (ox <= 0.0f || oy <= 0.0f) continue;
                    moved = true;
                    // Push along the axis that needs less movement; ties (same spot) go sideways.
                    if (ox / gx < oy / gy) {
                        const f32 d = (dx >= 0.0f ? 0.5f : -0.5f) * (ox + 0.5f);
                        pa.x -= d; pb.x += d;
                    } else {
                        const f32 d = (dy >= 0.0f ? 0.5f : -0.5f) * (oy + 0.5f);
                        pa.y -= d; pb.y += d;
                    }
                }
            }
            if (!moved) break;
        }
        for (const auto& [guid, p] : pos) st.node_pos[guid] = p;
    }

    void draw_level_wiring_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                  const platform::Input& input, const renderer::Camera& cam, f32 sc,
                                  bool is_focused, bool lmb_dbl) {
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col_smart{0.18f, 0.94f, 0.72f, 1.0f};
        const Vec4 col_amber = theme.warning;
        const Vec4 col_accent = theme.accent;
        const Vec4 col_danger = theme.danger;
        const Vec4 col_text = theme.text;
        const Vec4 col_muted = theme.muted_text;
        const Vec4 col_border = theme.border;
        const Vec4 col_card = theme.card;
        const Vec4 col_light{1.0f, 0.86f, 0.42f, 1.0f};
        const Vec4 slot_col[2] = {col_smart, col_amber};

        if (!uictx.begin_floating_window(win_level_wiring_, "Level Wiring  -  Event Wiring between scene actors",
                                         renderer::UiIcon::Grid, col_smart, floating_z_counter_, is_focused, lmb_dbl, 0.0f)) {
            return;
        }
        auto& st = level_wiring_;
        const f32 x0 = uictx.x, w0 = uictx.w;
        const f32 top_y = uictx.y;
        const f32 body_h = std::max(240.0f * sc, win_level_wiring_.y + win_level_wiring_.h * sc - top_y - 12.0f * sc);
        const f32 mx = uictx.mx, my = uictx.my;
        const bool lmb_p = uictx.lmb_press && !uictx.blocked;
        const bool lmb_d = uictx.lmb_down;
        const bool rmb_d = input.is_down(platform::MouseButton::Right);

        // ---- Nodes ----
        std::vector<int> nodes;
        for (usize i = 0; i < entities.size(); ++i) {
            if (!level_wiring_shows(entities[i])) continue;
            (void)ensure_entity_guid(entities[i]);
            nodes.push_back(static_cast<int>(i));
        }
        bool need_layout = nodes.size() != st.layout_nodes;
        for (int i : nodes) need_layout |= !st.node_pos.contains(entities[static_cast<usize>(i)].guid);
        if (need_layout) { level_wiring_layout(nodes); st.fit_pending = true; }
        auto node_of = [&](u64 guid) -> int {
            if (guid == 0u) return -1;
            const int idx = find_entity_by_guid(guid);
            return (idx >= 0 && level_wiring_shows(entities[static_cast<usize>(idx)])) ? idx : -1;
        };
        if (st.sel_node != 0u && node_of(st.sel_node) < 0) st.sel_node = 0u;
        if (st.wire_sender != 0u) {
            const int si = node_of(st.wire_sender);
            const u64 t = si < 0 ? 0u : (st.wire_slot == 0 ? entities[static_cast<usize>(si)].smart->link_target_guid
                                                           : entities[static_cast<usize>(si)].smart->link_target_guid_2);
            if (si < 0 || t == 0u) { st.wire_sender = 0u; st.wire_slot = -1; }
        }

        // ---- Layout: toolbar | canvas + side panel ----
        const f32 bar_h = 24.0f * sc;
        const f32 panel_w = std::clamp(w0 * 0.30f, 210.0f * sc, 270.0f * sc);
        const f32 can_x = x0, can_y = top_y + bar_h + 6.0f * sc;
        const f32 can_w = std::max(160.0f * sc, w0 - panel_w - 8.0f * sc);
        const f32 can_h = std::max(140.0f * sc, body_h - bar_h - 6.0f * sc);
        const f32 pnl_x = can_x + can_w + 8.0f * sc, pnl_w = w0 - can_w - 8.0f * sc;

        auto fit_view = [&]() {
            if (st.node_pos.empty()) { st.pan = {20.0f, 20.0f}; st.zoom = 1.0f; return; }
            f32 lo_x = 1e9f, lo_y = 1e9f, hi_x = -1e9f, hi_y = -1e9f;
            for (const auto& [g, p] : st.node_pos) {
                lo_x = std::min(lo_x, p.x); lo_y = std::min(lo_y, p.y);
                hi_x = std::max(hi_x, p.x + kLwNodeW); hi_y = std::max(hi_y, p.y + kLwNodeH);
            }
            const f32 pad = 40.0f;
            st.zoom = std::clamp(std::min(can_w / ((hi_x - lo_x + pad * 2.0f) * sc), can_h / ((hi_y - lo_y + pad * 2.0f) * sc)), 0.3f, 1.25f);
            const f32 z = st.zoom * sc;
            st.pan.x = (can_w / z - (hi_x - lo_x)) * 0.5f - lo_x;
            st.pan.y = (can_h / z - (hi_y - lo_y)) * 0.5f - lo_y;
        };
        if (st.fit_pending) { st.fit_pending = false; fit_view(); }

        // ---- Toolbar ----
        {
            f32 bx = x0;
            if (uictx.button_at(bx, top_y, 104.0f * sc, bar_h, "Map Layout", false, col_accent, theme.font_caption,
                                "Place nodes like a top-down map of the level")) {
                level_wiring_layout(nodes);
                fit_view();
            }
            bx += 110.0f * sc;
            if (uictx.button_at(bx, top_y, 56.0f * sc, bar_h, "Fit", false, col_accent, theme.font_caption, "Frame all nodes")) fit_view();
            bx += 64.0f * sc;
            usize wires = 0;
            for (int i : nodes) {
                const SmartActorData& s = entities[static_cast<usize>(i)].smart.get();
                wires += (node_of(s.link_target_guid) >= 0 ? 1u : 0u) + (node_of(s.link_target_guid_2) >= 0 ? 1u : 0u);
            }
            const std::string hint = std::format("{} actors | {} wires  |  drag a pin onto a target | click a wire to edit | Del removes",
                                                 nodes.size(), wires);
            ui.text(bx, uictx.text_y(top_y, bar_h, theme.font_caption * sc),
                    renderer::ui_fit_label(ui, hint, theme.font_caption * sc, x0 + w0 - bx), theme.font_caption * sc, col_muted);
        }

        // ---- Canvas: pan / zoom ----
        ui.rect_rounded(can_x, can_y, can_w, can_h, 6.0f * sc, theme.well, col_border, 1.0f * sc);
        const bool can_hov = uictx.hit_rect(can_x, can_y, can_w, can_h);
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
            const f32 z_old = st.zoom * sc;
            const f32 gx = (mx - can_x) / z_old - st.pan.x, gy = (my - can_y) / z_old - st.pan.y;
            st.zoom = std::clamp(st.zoom + input.wheel_delta() * 0.08f, 0.3f, 1.6f);
            const f32 z_new = st.zoom * sc;
            st.pan.x = (mx - can_x) / z_new - gx;
            st.pan.y = (my - can_y) / z_new - gy;
        }
        const f32 z = st.zoom * sc;
        auto to_screen = [&](Vec2 g) -> Vec2 { return {can_x + (g.x + st.pan.x) * z, can_y + (g.y + st.pan.y) * z}; };
        auto to_graph = [&](f32 sx, f32 sy) -> Vec2 { return {(sx - can_x) / z - st.pan.x, (sy - can_y) / z - st.pan.y}; };
        auto in_rect = [](f32 px, f32 py, f32 rx, f32 ry, f32 rw, f32 rh) { return px >= rx && px <= rx + rw && py >= ry && py <= ry + rh; };
        auto node_tl = [&](u64 guid) -> Vec2 { auto it = st.node_pos.find(guid); return to_screen(it != st.node_pos.end() ? it->second : Vec2{}); };
        auto out_pin = [&](u64 guid) -> Vec2 { const Vec2 p = node_tl(guid); return {p.x + kLwNodeW * z, p.y + kLwNodeH * 0.5f * z}; };
        auto in_pin = [&](u64 guid) -> Vec2 { const Vec2 p = node_tl(guid); return {p.x, p.y + kLwNodeH * 0.5f * z}; };
        auto bezier = [&](Vec2 p0, Vec2 p1, std::array<Vec2, 19>& pts) {
            const f32 span = std::max(40.0f * sc, std::abs(p1.x - p0.x) * 0.5f);
            const Vec2 c0{p0.x + span, p0.y}, c1{p1.x - span, p1.y};
            for (int s = 0; s <= 18; ++s) {
                const f32 t = static_cast<f32>(s) / 18.0f, u = 1.0f - t;
                pts[static_cast<usize>(s)] = {u * u * u * p0.x + 3.0f * u * u * t * c0.x + 3.0f * u * t * t * c1.x + t * t * t * p1.x,
                                              u * u * u * p0.y + 3.0f * u * u * t * c0.y + 3.0f * u * t * t * c1.y + t * t * t * p1.y};
            }
        };
        auto seg_dist = [](Vec2 p, Vec2 a, Vec2 b) {
            const f32 vx = b.x - a.x, vy = b.y - a.y;
            const f32 l2 = vx * vx + vy * vy;
            const f32 t = l2 > 1e-6f ? std::clamp(((p.x - a.x) * vx + (p.y - a.y) * vy) / l2, 0.0f, 1.0f) : 0.0f;
            const f32 dx = a.x + vx * t - p.x, dy = a.y + vy * t - p.y;
            return std::sqrt(dx * dx + dy * dy);
        };

        // ---- Hit testing ----
        u64 hov_node = 0u, hov_pin = 0u, hov_wire_sender = 0u;
        int hov_wire_slot = -1;
        if (can_hov) {
            for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
                const CraftEntity& e = entities[static_cast<usize>(*it)];
                if (e.smart->enabled) {
                    const Vec2 op = out_pin(e.guid);
                    if (std::abs(mx - op.x) <= 9.0f * sc && std::abs(my - op.y) <= 9.0f * sc) { hov_pin = e.guid; break; }
                }
                const Vec2 tl = node_tl(e.guid);
                if (in_rect(mx, my, tl.x, tl.y, kLwNodeW * z, kLwNodeH * z)) { hov_node = e.guid; break; }
            }
            if (hov_node == 0u && hov_pin == 0u) {
                f32 best = 7.0f * sc;
                std::array<Vec2, 19> pts{};
                for (int i : nodes) {
                    const CraftEntity& e = entities[static_cast<usize>(i)];
                    const u64 tg[2] = {e.smart->link_target_guid, e.smart->link_target_guid_2};
                    for (int sl = 0; sl < 2; ++sl) {
                        if (node_of(tg[sl]) < 0) continue;
                        bezier(out_pin(e.guid), in_pin(tg[sl]), pts);
                        for (usize k = 1; k < pts.size(); ++k) {
                            const f32 d = seg_dist({mx, my}, pts[k - 1u], pts[k]);
                            if (d < best) { best = d; hov_wire_sender = e.guid; hov_wire_slot = sl; }
                        }
                    }
                }
            }
        }

        // ---- Press / drag / release ----
        if (can_hov && lmb_p && st.link_from == 0u) {
            if (hov_pin != 0u) {
                st.link_from = hov_pin;
            } else if (hov_node != 0u) {
                st.sel_node = hov_node;
                st.wire_sender = 0u; st.wire_slot = -1;
                st.drag_node = hov_node;
                st.drag_last = to_graph(mx, my);
                const int idx = node_of(hov_node);
                if (idx >= 0) select_single(idx); // the actor is selected in the scene too
            } else if (hov_wire_sender != 0u) {
                st.wire_sender = hov_wire_sender; st.wire_slot = hov_wire_slot;
                st.sel_node = 0u;
            } else {
                st.sel_node = 0u;
                st.wire_sender = 0u; st.wire_slot = -1;
            }
        }
        if (lmb_d && st.drag_node != 0u) {
            const Vec2 gm = to_graph(mx, my);
            if (auto it = st.node_pos.find(st.drag_node); it != st.node_pos.end()) {
                it->second.x += gm.x - st.drag_last.x;
                it->second.y += gm.y - st.drag_last.y;
            }
            st.drag_last = gm;
        } else if (!lmb_d) {
            st.drag_node = 0u;
        }
        if (!lmb_d && st.link_from != 0u) {
            const u64 from = st.link_from;
            st.link_from = 0u;
            const int si = node_of(from), ti = node_of(hov_node);
            if (si >= 0 && ti >= 0 && ti != si) {
                CraftEntity& snd = entities[static_cast<usize>(si)];
                const CraftEntity& tgt = entities[static_cast<usize>(ti)];
                if (snd.group_id != 0u && snd.group_id == tgt.group_id) {
                    toast("Cannot wire an actor to a part of its own group");
                } else if (snd.smart->link_target_guid == tgt.guid || snd.smart->link_target_guid_2 == tgt.guid) {
                    toast(snd.name + " is already wired to " + tgt.name);
                } else {
                    push_undo("Wire " + snd.name + " -> " + tgt.name);
                    int slot = 0;
                    if (node_of(snd.smart->link_target_guid) < 0) snd.smart->link_target_guid = tgt.guid;
                    else if (node_of(snd.smart->link_target_guid_2) < 0) { snd.smart->link_target_guid_2 = tgt.guid; slot = 1; }
                    else { snd.smart->link_target_guid_2 = tgt.guid; slot = 1; toast("Both targets were used: replaced Target #2"); }
                    // First wire of a sender: pick the action the target most likely wants (same as "Nearest").
                    if (slot == 0) {
                        if (tgt.kind == EntityKind::PointLight) snd.smart->link_action = SmartLinkAction::ToggleLight;
                        else if (tgt.smart->role == SmartActorRole::InteractiveDoor) snd.smart->link_action = SmartLinkAction::UnlockAndOpen;
                        else if (tgt.smart->role == SmartActorRole::ExplosiveBarrel) snd.smart->link_action = SmartLinkAction::Detonate;
                        else if (tgt.smart->role == SmartActorRole::EnemyGuard) snd.smart->link_action = SmartLinkAction::SpawnAmbushAI;
                    }
                    st.wire_sender = snd.guid; st.wire_slot = slot; st.sel_node = 0u;
                }
            }
        }
        auto remove_wire = [&](u64 sender, int slot) {
            const int si = node_of(sender);
            if (si < 0) return;
            CraftEntity& snd = entities[static_cast<usize>(si)];
            push_undo("Remove wire from " + snd.name);
            if (slot == 0) { snd.smart->link_target_guid = snd.smart->link_target_guid_2; snd.smart->link_target_guid_2 = 0u; }
            else snd.smart->link_target_guid_2 = 0u;
            st.wire_sender = 0u; st.wire_slot = -1;
        };
        if (can_hov && st.wire_sender != 0u && input.was_pressed(platform::Key::Delete)) remove_wire(st.wire_sender, st.wire_slot);

        // ---- Draw ----
        ui.push_clip(can_x, can_y, can_w, can_h);
        {
            const f32 step = 40.0f * z;
            if (step > 8.0f * sc) {
                const Vec4 gcol = renderer::ui_alpha(col_border, 0.35f);
                const f32 ox = std::fmod(st.pan.x * z, step), oy = std::fmod(st.pan.y * z, step);
                for (f32 gx = can_x + (ox < 0.0f ? ox + step : ox); gx < can_x + can_w; gx += step) ui.line(gx, can_y, gx, can_y + can_h, 1.0f, gcol);
                for (f32 gy = can_y + (oy < 0.0f ? oy + step : oy); gy < can_y + can_h; gy += step) ui.line(can_x, gy, can_x + can_w, gy, 1.0f, gcol);
            }
        }
        const f32 fs_hdr = std::max(8.0f * sc, theme.font_label * z);
        const f32 fs_row = std::max(7.5f * sc, theme.font_caption * z);
        {
            std::array<Vec2, 19> pts{};
            for (int i : nodes) {
                const CraftEntity& e = entities[static_cast<usize>(i)];
                const u64 tg[2] = {e.smart->link_target_guid, e.smart->link_target_guid_2};
                for (int sl = 0; sl < 2; ++sl) {
                    if (node_of(tg[sl]) < 0) continue;
                    const bool sel = st.wire_sender == e.guid && st.wire_slot == sl;
                    const bool hov = hov_wire_sender == e.guid && hov_wire_slot == sl;
                    bezier(out_pin(e.guid), in_pin(tg[sl]), pts);
                    const Vec4 wc = sel ? col_text : renderer::ui_alpha(slot_col[sl], hov ? 1.0f : 0.85f);
                    for (usize k = 1; k < pts.size(); ++k) ui.line(pts[k - 1u].x, pts[k - 1u].y, pts[k].x, pts[k].y, (sel || hov ? 2.8f : 2.0f) * sc, wc);
                    std::string lbl = std::format("#{} {}", sl + 1, smart_link_action_label(e.smart->link_action));
                    if (e.smart->signal_delay_sec > 0.05f) lbl += std::format("  {:.1f}s", e.smart->signal_delay_sec);
                    const f32 tw = ui.measure_text(lbl, fs_row) + 10.0f * sc, th = fs_row + 6.0f * sc;
                    const Vec2 mid = pts[9];
                    ui.rect_rounded(mid.x - tw * 0.5f, mid.y - th * 0.5f, tw, th, th * 0.5f, theme.well, slot_col[sl], 1.0f * sc);
                    ui.text(mid.x - tw * 0.5f + 5.0f * sc, mid.y - th * 0.5f + 3.0f * sc, lbl, fs_row, slot_col[sl]);
                }
            }
            if (st.link_from != 0u) {
                bezier(out_pin(st.link_from), {mx, my}, pts);
                for (usize k = 1; k < pts.size(); ++k) ui.line(pts[k - 1u].x, pts[k - 1u].y, pts[k].x, pts[k].y, 2.4f * sc, col_smart);
            }
        }
        for (int i : nodes) {
            const CraftEntity& e = entities[static_cast<usize>(i)];
            const Vec2 tl = node_tl(e.guid);
            const f32 w = kLwNodeW * z, h = kLwNodeH * z;
            const bool is_light = !e.smart->enabled;
            const bool sel = st.sel_node == e.guid || (st.link_from != 0u && hov_node == e.guid && hov_node != st.link_from);
            const Vec4 tint = is_light ? col_light : col_smart;
            ui.rect_rounded(tl.x, tl.y, w, h, 6.0f * sc, col_card, sel ? col_text : renderer::ui_alpha(tint, 0.75f), (sel ? 2.0f : 1.2f) * sc);
            ui.rect_rounded(tl.x, tl.y, 5.0f * sc, h, 3.0f * sc, tint);
            ui.text(tl.x + 11.0f * sc, tl.y + 6.0f * z, renderer::ui_fit_label(ui, e.name, fs_hdr, w - 26.0f * sc), fs_hdr, col_text);
            const char* sub = is_light ? "Point Light" : smart_role_label(e.smart->role);
            ui.text(tl.x + 11.0f * sc, tl.y + 25.0f * z, renderer::ui_fit_label(ui, sub, fs_row, w - 26.0f * sc), fs_row, col_muted);
            const Vec2 ip = in_pin(e.guid);
            ui.circle_filled(ip.x, ip.y, 4.5f * sc, renderer::ui_alpha(col_muted, 0.9f), 12);
            if (e.smart->enabled) {
                const Vec2 op = out_pin(e.guid);
                const bool ph = hov_pin == e.guid || st.link_from == e.guid;
                ui.circle_filled(op.x, op.y, (ph ? 6.5f : 5.0f) * sc, col_smart, 14);
            }
        }
        if (nodes.empty()) {
            const std::string msg = "No Smart Actors or lights in this scene yet";
            ui.text(can_x + (can_w - ui.measure_text(msg, theme.font_body * sc)) * 0.5f, can_y + can_h * 0.45f, msg, theme.font_body * sc, col_muted);
        }
        ui.pop_clip();

        // ---- Side panel ----
        {
            const f32 sx = uictx.x, sw = uictx.w, sy = uictx.y;
            uictx.x = pnl_x + 10.0f * sc;
            uictx.w = pnl_w - 20.0f * sc;
            uictx.y = can_y + 8.0f * sc;
            const f32 bw = uictx.w;
            const int wsi = node_of(st.wire_sender);
            const int nsi = node_of(st.sel_node);
            if (wsi >= 0 && st.wire_slot >= 0) {
                CraftEntity& snd = entities[static_cast<usize>(wsi)];
                const u64 tg = st.wire_slot == 0 ? snd.smart->link_target_guid : snd.smart->link_target_guid_2;
                const int ti = node_of(tg);
                ui.text(uictx.x, uictx.y, std::format("WIRE #{}", st.wire_slot + 1), theme.font_caption * sc, slot_col[st.wire_slot]);
                uictx.y += 18.0f * sc;
                ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, snd.name + "  ->  " + (ti >= 0 ? entities[static_cast<usize>(ti)].name : std::string("?")),
                                                                  theme.font_body * sc, bw), theme.font_body * sc, col_text);
                uictx.y += 22.0f * sc;
                ui.text(uictx.x, uictx.y, "ACTION (shared by the sender's wires)", theme.font_caption * sc, col_muted);
                uictx.y += 17.0f * sc;
                for (int a = 0; a < 7; ++a) {
                    const auto act = static_cast<SmartLinkAction>(a);
                    if (uictx.button_at(uictx.x, uictx.y, bw, 21.0f * sc, smart_link_action_label(act), snd.smart->link_action == act,
                                        col_amber, theme.font_caption) && snd.smart->link_action != act) {
                        push_undo("Wire action");
                        snd.smart->link_action = act;
                    }
                    uictx.y += 24.0f * sc;
                }
                uictx.y += 4.0f * sc;
                (void)uictx.property_slider(9010u, "Delay", snd.smart->signal_delay_sec, 0.0f, 10.0f, col_amber, "%.1f s");
                if (uictx.button_at(uictx.x, uictx.y, bw, 22.0f * sc, snd.smart->trigger_one_shot ? "One-Shot: ON" : "One-Shot: OFF",
                                    snd.smart->trigger_one_shot, col_accent, theme.font_caption,
                                    "Trigger Zones fire their wire only the first time")) {
                    push_undo("Wire one-shot");
                    snd.smart->trigger_one_shot = !snd.smart->trigger_one_shot;
                }
                uictx.y += 28.0f * sc;
                const f32 hb = (bw - 6.0f * sc) * 0.5f;
                if (uictx.button_at(uictx.x, uictx.y, hb, 23.0f * sc, "Test Signal", false, col_smart, theme.font_caption,
                                    "Fire this sender's wires now")) {
                    dispatch_smart_signal(wsi, cam.position, world, true);
                }
                if (uictx.button_at(uictx.x + hb + 6.0f * sc, uictx.y, hb, 23.0f * sc, "Remove Wire", false, col_danger, theme.font_caption,
                                    "Remove this wire (Del over the canvas)")) {
                    remove_wire(st.wire_sender, st.wire_slot);
                }
                uictx.y += 28.0f * sc;
            } else if (nsi >= 0) {
                CraftEntity& e = entities[static_cast<usize>(nsi)];
                ui.text(uictx.x, uictx.y, e.smart->enabled ? smart_role_label(e.smart->role) : "Point Light", theme.font_caption * sc, col_muted);
                uictx.y += 18.0f * sc;
                ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, e.name, theme.font_body * sc, bw), theme.font_body * sc, col_text);
                uictx.y += 24.0f * sc;
                if (e.smart->enabled) {
                    const int t1 = node_of(e.smart->link_target_guid), t2 = node_of(e.smart->link_target_guid_2);
                    ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, "#1: " + (t1 >= 0 ? entities[static_cast<usize>(t1)].name : std::string("-")),
                                                                      theme.font_caption * sc, bw), theme.font_caption * sc, col_smart);
                    uictx.y += 17.0f * sc;
                    ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, "#2: " + (t2 >= 0 ? entities[static_cast<usize>(t2)].name : std::string("-")),
                                                                      theme.font_caption * sc, bw), theme.font_caption * sc, col_amber);
                    uictx.y += 22.0f * sc;
                    const f32 hb = (bw - 6.0f * sc) * 0.5f;
                    const bool p1 = smart_link_picking_active_ && smart_link_sender_idx_ == nsi && smart_link_pick_slot_ == 0;
                    const bool p2 = smart_link_picking_active_ && smart_link_sender_idx_ == nsi && smart_link_pick_slot_ == 1;
                    if (uictx.button_at(uictx.x, uictx.y, hb, 22.0f * sc, p1 ? "Click in 3D.." : "Pick #1 in 3D", p1, col_smart, theme.font_caption)) {
                        smart_link_picking_active_ = !p1; smart_link_sender_idx_ = nsi; smart_link_pick_slot_ = 0;
                        if (smart_link_picking_active_) toast("Click Target #1 in the 3D Viewport (Esc cancels)");
                    }
                    if (uictx.button_at(uictx.x + hb + 6.0f * sc, uictx.y, hb, 22.0f * sc, p2 ? "Click in 3D.." : "Pick #2 in 3D", p2, col_amber, theme.font_caption)) {
                        smart_link_picking_active_ = !p2; smart_link_sender_idx_ = nsi; smart_link_pick_slot_ = 1;
                        if (smart_link_picking_active_) toast("Click Target #2 in the 3D Viewport (Esc cancels)");
                    }
                    uictx.y += 27.0f * sc;
                    if (uictx.button_at(uictx.x, uictx.y, hb, 22.0f * sc, "Wire Nearest", false, col_accent, theme.font_caption,
                                        "Wire Target #1 to the nearest Smart Actor or light")) {
                        push_undo("Wire nearest");
                        (void)link_smart_actor_to_nearest(nsi);
                    }
                    if (uictx.button_at(uictx.x + hb + 6.0f * sc, uictx.y, hb, 22.0f * sc, "Clear Wires", false, col_muted, theme.font_caption)) {
                        push_undo("Clear wires");
                        e.smart->link_target_guid = 0u; e.smart->link_target_guid_2 = 0u;
                    }
                    uictx.y += 27.0f * sc;
                    if (uictx.button_at(uictx.x, uictx.y, bw, 22.0f * sc, "Test Signal", false, col_smart, theme.font_caption)) {
                        dispatch_smart_signal(nsi, cam.position, world, true);
                    }
                    uictx.y += 27.0f * sc;
                } else {
                    ui.text(uictx.x, uictx.y, "Lights are wire targets only (Toggle Light).", theme.font_caption * sc, col_muted);
                    uictx.y += 20.0f * sc;
                }
            } else {
                ui.text(uictx.x, uictx.y, "LEVEL WIRING", theme.font_caption * sc, col_muted);
                uictx.y += 20.0f * sc;
                const char* lines[] = {"Drag from a Smart Actor's green pin", "onto another node to wire it.",
                                       "", "Click a wire to set its action,", "delay and one-shot.",
                                       "", "Click a node to select the actor."};
                for (const char* l : lines) {
                    ui.text(uictx.x, uictx.y, l, theme.font_caption * sc, col_muted);
                    uictx.y += 16.0f * sc;
                }
                draw_game_rules_panel(uictx, ui, sc); // Phase H.1: lives, respawn delay, variables between levels
            }
            uictx.x = sx; uictx.w = sw; uictx.y = sy;
        }

        uictx.end_floating_window(win_level_wiring_);
    }
