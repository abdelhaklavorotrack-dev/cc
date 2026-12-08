        // ============================================================ NOVA STUDIO 1.0 CHROME SHELL (#080d16)
        // Frame the 3D Viewport cleanly with exact #080d16 backdrop strips (ZERO pixels drawn over main_viewport_rect!)
        if (!viewport_maximized) {
            ui.rect(0.0f, 0.0f, W, top_h + gap, col_chrome);
            ui.rect(0.0f, top_h + gap, vp_panel_x, H - (top_h + gap), col_chrome);
            ui.rect(vp_panel_x + vp_panel_w, top_h + gap, std::max(0.0f, W - (vp_panel_x + vp_panel_w)), H - (top_h + gap), col_chrome);
            ui.rect(vp_panel_x, vp_panel_y + vp_panel_h, vp_panel_w, std::max(0.0f, H - (vp_panel_y + vp_panel_h)), col_chrome);
            // Viewport panel header & outer 6px card frame around the live 3D Vulkan canvas (vwrap)
            ui.rect(vp_panel_x, vp_panel_y, vp_panel_w, vp_tab_h, col_panel);
            ui.rect(vp_panel_x, vp_y0, 6.0f * sc, vp_y1 - vp_y0, col_panel);
            ui.rect(vp_x1, vp_y0, 6.0f * sc, vp_y1 - vp_y0, col_panel);
            ui.rect(vp_panel_x, vp_y1, vp_panel_w, 6.0f * sc, col_panel);
            ui.rect_outline(vp_panel_x, vp_panel_y, vp_panel_w, vp_panel_h, 1.0f * sc, col_border);
            ui.rect_outline(vp_x0, vp_y0, vp_x1 - vp_x0, vp_y1 - vp_y0,
                            (!editor_mode && play_mouse_captured) ? 2.0f * sc : 1.0f * sc,
                            (!editor_mode && play_mouse_captured) ? col_green : col_border_hi);
        } else if (viewport_layout != ViewportLayout::Single && main_viewport_rect.z > 64.0f && main_viewport_rect.w > 64.0f) {
            // Maximized multi-viewport (Dual 3D / Split2 / Quad4): paint crisp #080d16 everywhere outside main_viewport_rect!
            const f32 mrx0 = main_viewport_rect.x;
            const f32 mry0 = main_viewport_rect.y;
            const f32 mrx1 = mrx0 + main_viewport_rect.z;
            const f32 mry1 = mry0 + main_viewport_rect.w;
            ui.rect(0.0f, 0.0f, W, mry0, col_chrome);
            ui.rect(0.0f, mry0, mrx0, std::max(0.0f, H - mry0), col_chrome);
            ui.rect(mrx1, mry0, std::max(0.0f, W - mrx1), std::max(0.0f, H - mry0), col_chrome);
            ui.rect(mrx0, mry1, std::max(0.0f, mrx1 - mrx0), std::max(0.0f, H - mry1), col_chrome);
        } else {
            ui.rect(0.0f, 0.0f, W, top_h, col_chrome);
        }

        // Shared Workspace Sync Helper (keeps Model / Camera / Lighting / Render / Physics / Object tabs 100% synced!)
        const Vec4 col_model_accent{0.20f, 0.84f, 0.96f, 1.0f};
        auto sync_tab = [&](InspectorTab t) {
            if (t == InspectorTab::Model) {
                if (!mesh_edit.active) {
                    const Vec3 fwd_s = math::normalize(cam.target - cam.position);
                    enter_mesh_edit_mode(world, cam.position + fwd_s * 6.0f);
                } else {
                    inspector_tab = InspectorTab::Model;
                    right_panel_open = true;
                }
                active_rail_tab = 3;
                return;
            }
            if (mesh_edit.active) {
                mesh_edit.active = false;
                mesh_edit.op_mode = MeshOpMode::None;
                mesh_edit.isolate_view = false;
                mesh_edit.clear_selection();
            }
            inspector_tab = t;
            right_panel_open = true;
            inspect_sky = (t == InspectorTab::Lighting);
            inspect_camera = (t == InspectorTab::Camera);
            if (t == InspectorTab::Object) active_rail_tab = 0;
            else if (t == InspectorTab::Camera) active_rail_tab = 4;
            else if (t == InspectorTab::Physics) active_rail_tab = 5;
            else if (t == InspectorTab::Render || t == InspectorTab::Lighting) active_rail_tab = 6;
        };

        // ============================================================ ROW 1: TITLE BAR (40px — exact nova-studio.html)
        const f32 win_btn_w = 34.0f * sc;
        const f32 win_btn_h = 28.0f * sc;
        const f32 win_by = (title_h - win_btn_h) * 0.5f;
        f32 wx = W - 10.0f * sc;

        // Window Controls: [x] Close (#c0392b hover), [square] Maximize, [-] Minimize
        wx -= win_btn_w;
        {
            const bool hov = (mx >= wx && mx <= wx + win_btn_w && my >= win_by && my <= win_by + win_btn_h);
            if (hov) ui.rect_rounded(wx, win_by, win_btn_w, win_btn_h, 6.0f * sc, col_danger);
            ui.icon(renderer::UiIcon::Close, wx + win_btn_w * 0.5f, win_by + win_btn_h * 0.5f, 11.0f * sc, hov ? col_ink : col_text);
            if (hov && ui_lmb_press) win_action = WindowAction::Close;
        }
        wx -= (win_btn_w + 4.0f * sc);
        {
            const bool hov = (mx >= wx && mx <= wx + win_btn_w && my >= win_by && my <= win_by + win_btn_h);
            if (hov) ui.rect_rounded(wx, win_by, win_btn_w, win_btn_h, 6.0f * sc, col_card);
            const f32 cx = wx + win_btn_w * 0.5f, cy_b = win_by + win_btn_h * 0.5f, sz = 10.0f * sc;
            ui.rect_outline(cx - sz * 0.5f, cy_b - sz * 0.5f, sz, sz, 1.4f * sc, col_text);
            if (hov && ui_lmb_press) win_action = WindowAction::ToggleMaximize;
        }
        wx -= (win_btn_w + 4.0f * sc);
        {
            const bool hov = (mx >= wx && mx <= wx + win_btn_w && my >= win_by && my <= win_by + win_btn_h);
            if (hov) ui.rect_rounded(wx, win_by, win_btn_w, win_btn_h, 6.0f * sc, col_card);
            const f32 cx = wx + win_btn_w * 0.5f, cy_b = win_by + win_btn_h * 0.5f, arm = 5.0f * sc;
            ui.line(cx - arm, cy_b, cx + arm, cy_b, 1.6f * sc, col_text);
            if (hov && ui_lmb_press) win_action = WindowAction::Minimize;
        }

        // Right-aligned Real Hardware Telemetry Strip: FPS | CPU % | RAM GB | GPU ms (%) | VRAM GB | RT ON/OFF
        {
            const f64 ms = gpu_ms > 0.0 ? gpu_ms : 0.0;
            const int fps = static_cast<int>(std::round(live_fps > 0.5f ? live_fps : (ms > 0.1 ? 1000.0 / ms : 0.0)));
            const std::string rt_s = render_controls.path_tracing ? "PT LIVE" : (render_controls.ray_tracing ? "RT ON" : "RASTER");
            const std::string vram_s = (live_vram_total_gb > 0.1f)
                ? std::format("VRAM {:.1f}/{:.0f}GB", live_vram_used_gb, live_vram_total_gb)
                : std::string("VRAM --");
            const std::string gpu_s = std::format("GPU {:.1f}ms ({:.0f}%)", ms, live_gpu_pct);
            const std::string ram_s = (live_ram_total_gb > 0.1f)
                ? std::format("RAM {:.1f}/{:.0f}GB", live_ram_used_gb, live_ram_total_gb)
                : std::string("RAM --");
            const std::string cpu_s = std::format("CPU {:.0f}%", live_cpu_pct);
            const std::string fps_s = std::format("FPS {}", fps);
            const f32 fs_st = 11.6f * sc;
            const f32 ty_st = (title_h - fs_st) * 0.5f;
            const f32 gap_st = 12.0f * sc;

            const Vec4 fps_col = (fps >= 60) ? col_green : (fps >= 30 ? col_amber : col_danger);
            const Vec4 cpu_col = (live_cpu_pct >= 85.0f) ? col_danger : (live_cpu_pct >= 60.0f ? col_amber : col_text);
            const f32 ram_frac = (live_ram_total_gb > 0.1f) ? (live_ram_used_gb / live_ram_total_gb) : 0.0f;
            const Vec4 ram_col = (ram_frac >= 0.85f) ? col_danger : (ram_frac >= 0.65f ? col_amber : col_text);
            const Vec4 gpu_col = (ms >= 16.0) ? col_danger : (ms >= 8.0 ? col_amber : col_text);
            const f32 vram_frac = (live_vram_total_gb > 0.1f) ? (live_vram_used_gb / live_vram_total_gb) : 0.0f;
            const Vec4 vram_col = (vram_frac >= 0.90f) ? col_danger : (vram_frac >= 0.75f ? col_amber : col_accent);

            const f32 w_rt = ui.measure_text(rt_s, fs_st);
            wx -= (w_rt + gap_st);
            ui.text(wx, ty_st, rt_s, fs_st, render_controls.ray_tracing ? col_accent : col_muted);

            const f32 w_vram = ui.measure_text(vram_s, fs_st);
            wx -= (w_vram + gap_st);
            ui.text(wx, ty_st, vram_s, fs_st, vram_col);

            const f32 w_gpu = ui.measure_text(gpu_s, fs_st);
            wx -= (w_gpu + gap_st);
            ui.text(wx, ty_st, gpu_s, fs_st, gpu_col);

            const f32 w_ram = ui.measure_text(ram_s, fs_st);
            wx -= (w_ram + gap_st);
            ui.text(wx, ty_st, ram_s, fs_st, ram_col);

            const f32 w_cpu = ui.measure_text(cpu_s, fs_st);
            wx -= (w_cpu + gap_st);
            ui.text(wx, ty_st, cpu_s, fs_st, cpu_col);

            const f32 w_fps = ui.measure_text(fps_s, fs_st);
            wx -= (w_fps + gap_st);
            ui.text(wx, ty_st, fps_s, fs_st, fps_col);
        }
        const f32 title_right_edge = wx - 10.0f * sc;

        // Left: NOVA Gradient 'N' Logo + "NOVA Studio 1.0" + Top Menus (Project, Edit, Scene, Assets, Tools, Window, Help)
        f32 tx = 10.0f * sc;
        ui.draw_nova_logo(tx, (title_h - 28.0f * sc) * 0.5f, 28.0f * sc);
        tx += 34.0f * sc;
        ui.text(tx, (title_h - 14.5f * sc) * 0.5f, "NOVA Studio 1.0", 14.5f * sc, col_text);
        tx += ui.measure_text("NOVA Studio 1.0", 14.5f * sc) + 18.0f * sc;

        bool file_btn_hit = false;
        {
            constexpr std::array<const char*, 7> kTopMenus = {
                "Project", "Edit", "Scene", "Assets", "Tools", "Window", "Help"
            };
            for (int mi = 0; mi < 7; ++mi) {
                const std::string_view lbl = kTopMenus[static_cast<usize>(mi)];
                const f32 fs = 13.0f * sc;
                const f32 mw = ui.measure_text(lbl, fs) + 20.0f * sc;
                if (tx + mw > title_right_edge) break;
                const f32 mh = 28.0f * sc, my0 = (title_h - mh) * 0.5f;
                const bool act = (open_top_menu_ == mi);
                const bool hov = (mx >= tx && mx <= tx + mw && my >= my0 && my <= my0 + mh);
                if (act || hov) ui.rect_rounded(tx, my0, mw, mh, 6.0f * sc, act ? col_selected : col_card);
                ui.text(tx + 10.0f * sc, (title_h - fs) * 0.5f, lbl, fs,
                        (act || hov) ? col_text : col_muted);
                top_menu_x_[static_cast<usize>(mi)] = tx;
                if (hov && open_top_menu_ >= 0 && open_top_menu_ != mi) {
                    open_top_menu_ = mi; // FrostEd / VS Code smooth hover-scrub between menus!
                    top_menu_from_toolbar_ = false;
                }
                if (hov && ui_lmb_press) {
                    open_top_menu_ = (open_top_menu_ == mi) ? -1 : mi;
                    top_menu_from_toolbar_ = false;
                    open_vp_menu_ = -1;
                    file_btn_hit = true;
                }
                tx += mw + 2.0f * sc;
            }
        }
        // Native OS draggable title bar region: empty space between "Help" menu and window buttons (– □ ×)!
        title_drag_rect = {tx + 4.0f * sc, 0.0f, W - (win_btn_w * 3.0f + 22.0f * sc), title_h};

        // ============================================================ ROW 2: ACTION TOOLBAR (46px — exact nova-studio.html)
        tutorial_.begin_frame();
        if (main_viewport_rect.z > 64.0f && main_viewport_rect.w > 64.0f) {
            tutorial_.register_anchor("viewport.main", {main_viewport_rect.x, main_viewport_rect.y, main_viewport_rect.z, main_viewport_rect.w});
        }
        if (right_panel_open && !viewport_maximized) {
            tutorial_.register_anchor("inspector.panel", {W - right_w, top_h, right_w, H - top_h - status_h});
        }
        if (left_panel_open && !viewport_maximized) {
            tutorial_.register_anchor("outliner.panel", {0.0f, top_h, left_w, H - top_h - status_h});
        }
        const f32 tb_y = title_h + 4.0f * sc;
        const f32 tb_h = 36.0f * sc;
        f32 bx_t = 10.0f * sc;
        const Vec4 sel_blue_border = col_accent;

        // 1. Green Solid [> Play | v] Split Button (Play in Viewport default, Fullscreen as option!)
        bool play_menu_hit = false;
        {
            const f32 pw = 76.0f * sc;
            const f32 dw = 22.0f * sc;
            tutorial_.register_anchor("toolbar.play", {bx_t, tb_y, pw, tb_h});
            const bool hov_p = (mx >= bx_t && mx <= bx_t + pw && my >= tb_y && my <= tb_y + tb_h);
            const bool hov_d = (mx >= bx_t + pw + 1.0f * sc && mx <= bx_t + pw + 1.0f * sc + dw && my >= tb_y && my <= tb_y + tb_h);
            const Vec4 play_bg = !editor_mode
                                     ? col_green
                                     : (hov_p ? renderer::ui_shade(col_green, -0.10f) : col_green);
            ui.rect_rounded(bx_t, tb_y, pw, tb_h, 7.0f * sc, play_bg,
                            col_green, 1.0f * sc);
            ui.icon(renderer::UiIcon::Play, bx_t + 19.0f * sc, tb_y + tb_h * 0.5f, 13.0f * sc, col_ink);
            ui.text(bx_t + 32.0f * sc, tb_y + (tb_h - 13.0f * sc) * 0.5f, editor_mode ? "Play" : "Live", 13.0f * sc, col_ink);
            if (hov_p && ui_lmb_press) {
                if (editor_mode) {
                    if (is_editor_simulate_active()) stop_editor_simulate(world);
                    exit_mesh_edit_mode();
                    enter_play_mode();
                } else if (!play_fullscreen) {
                    play_mouse_captured = true;
                }
            }
            // Attached [v] Play Mode Options Dropdown (In Viewport vs Fullscreen!)
            const f32 dx_p = bx_t + pw + 2.0f * sc;
            play_menu_x_ = bx_t;
            ui.rect_rounded(dx_p, tb_y, dw, tb_h, 6.0f * sc,
                            (show_play_menu_ || hov_d) ? col_card_hi : col_card,
                            show_play_menu_ ? col_accent : col_border_hi, 1.0f * sc);
            ui.icon(renderer::UiIcon::ChevronDown, dx_p + dw * 0.5f, tb_y + tb_h * 0.5f, 11.0f * sc, col_text);
            if (hov_d && ui_lmb_press) {
                show_play_menu_ = !show_play_menu_;
                open_top_menu_ = -1;
                open_vp_menu_ = -1;
                play_menu_hit = true;
            }
            bx_t += pw + dw + 8.0f * sc;
        }
        // 1.5. [Simulate] Dedicated Physics + Ragdoll Actor Dragging Button (Alt+S) right next to Play!
        {
            const bool sim_on = is_editor_simulate_active();
            const char* sim_lbl = sim_on ? "Simulating" : "Simulate";
            const f32 sim_w = 28.0f * sc + ui.measure_text(sim_lbl, 12.5f * sc) + 12.0f * sc;
            const bool hov_s = (mx >= bx_t && mx <= bx_t + sim_w && my >= tb_y && my <= tb_y + tb_h);
            const Vec4 sim_cyan = col_accent;
            const Vec4 sim_bg = sim_on
                                    ? (hov_s ? theme.accent_hover : sim_cyan)
                                    : (hov_s ? col_card_hi : col_card);
            const Vec4 sim_bd = sim_on ? theme.accent_hover : (hov_s ? sim_cyan : col_border_hi);
            ui.rect_rounded(bx_t, tb_y, sim_w, tb_h, 7.0f * sc, sim_bg, sim_bd, 1.0f * sc);
            ui.icon(renderer::UiIcon::Play, bx_t + 16.0f * sc, tb_y + tb_h * 0.5f, 12.0f * sc, sim_on ? col_ink : sim_cyan);
            ui.text(bx_t + 28.0f * sc, tb_y + (tb_h - 13.0f * sc) * 0.5f,
                    sim_lbl, 12.5f * sc, sim_on ? col_ink : col_text);
            if (hov_s && ui_lmb_press && editor_mode) {
                if (sim_on) stop_editor_simulate(world);
                else start_editor_simulate(world);
            }
            bx_t += sim_w + 8.0f * sc;
        }
        // 2. [■ Stop / Reset] (bright Red when Playing or Simulating in Viewport!)
        {
            const bool any_live = (!editor_mode || is_editor_simulate_active());
            const f32 sw_b = 31.0f * sc + ui.measure_text("Stop", 13.0f * sc) + 12.0f * sc;
            const bool hov = (mx >= bx_t && mx <= bx_t + sw_b && my >= tb_y && my <= tb_y + tb_h);
            const Vec4 stop_bg = any_live
                                     ? renderer::ui_tint(hov ? col_card_hi : col_card, col_danger, hov ? 0.38f : 0.28f)
                                     : (hov ? col_card_hi : col_card);
            const Vec4 stop_bd = any_live ? col_danger : col_border_hi;
            ui.rect_rounded(bx_t, tb_y, sw_b, tb_h, 7.0f * sc, stop_bg, stop_bd, 1.0f * sc);
            ui.rect_rounded(bx_t + 12.0f * sc, tb_y + (tb_h - 13.0f * sc) * 0.5f, 13.0f * sc, 13.0f * sc, 3.0f * sc,
                            any_live ? col_ink : col_text);
            ui.text(bx_t + 31.0f * sc, tb_y + (tb_h - 13.0f * sc) * 0.5f, "Stop", 13.0f * sc, any_live ? col_ink : col_text);
            if (hov && ui_lmb_press) {
                if (!editor_mode) { stop_play_mode(world); }
                else if (is_editor_simulate_active()) { stop_editor_simulate(world); }
                else { exit_mesh_edit_mode(); toast("Scene ready in Editor"); }
            }
            bx_t += sw_b + 8.0f * sc;
        }
        // 3. [Save] (Quick Save active scene)
        {
            const f32 bw_b = 76.0f * sc;
            const bool hov = (mx >= bx_t && mx <= bx_t + bw_b && my >= tb_y && my <= tb_y + tb_h);
            ui.rect_rounded(bx_t, tb_y, bw_b, tb_h, 7.0f * sc, hov ? col_card_hi : col_card, col_border_hi, 1.0f * sc);
            ui.icon(renderer::UiIcon::Save, bx_t + 18.0f * sc, tb_y + tb_h * 0.5f, 14.0f * sc, col_text);
            ui.text(bx_t + 32.0f * sc, tb_y + (tb_h - 13.0f * sc) * 0.5f, "Save", 13.0f * sc, col_text);
            if (hov && ui_lmb_press) (void)save_active_scene();
            bx_t += bw_b + 10.0f * sc;
        }
        // 4. [Scene v] dropdown chip (shows active project/scene name!)
        {
            std::string sc_lbl = project_active ? current_project_name : "Scene";
            if (has_unsaved_changes()) sc_lbl += "*";
            const f32 sc_w = std::clamp(ui.measure_text(sc_lbl, 13.0f * sc) + 38.0f * sc, 98.0f * sc, 148.0f * sc);
            const bool hov = (mx >= bx_t && mx <= bx_t + sc_w && my >= tb_y && my <= tb_y + tb_h);
            ui.rect_rounded(bx_t, tb_y, sc_w, tb_h, 7.0f * sc, hov ? col_card_hi : col_card, col_border_hi, 1.0f * sc);
            ui.text(bx_t + 12.0f * sc, tb_y + (tb_h - 13.0f * sc) * 0.5f,
                    renderer::ui_fit_label(ui, sc_lbl, 13.0f * sc, sc_w - 30.0f * sc), 13.0f * sc, scene_dirty ? col_amber : col_text);
            ui.icon(renderer::UiIcon::ChevronDown, bx_t + sc_w - 14.0f * sc, tb_y + tb_h * 0.5f, 11.0f * sc, col_muted);
            if (hov && ui_lmb_press) {
                top_menu_toolbar_x_ = bx_t;
                top_menu_from_toolbar_ = true;
                open_top_menu_ = (open_top_menu_ == 2) ? -1 : 2;
                open_vp_menu_ = -1;
                show_play_menu_ = false;
                file_btn_hit = true;
            }
            bx_t += sc_w + 12.0f * sc;
        }

        // 5. Transform Tool Group: [Select] [Move W] [Rotate E] [Scale R] (#2f7bff solid blue when active!)
        auto tool_sq = [&](renderer::UiIcon ic, bool active_t, std::string_view /*tip*/) -> bool {
            const f32 sq = 40.0f * sc;
            const bool hov = (mx >= bx_t && mx <= bx_t + sq && my >= tb_y && my <= tb_y + tb_h);
            const Vec4 bg = active_t ? (hov ? theme.accent_hover : col_accent) : (hov ? col_card_hi : col_card);
            const Vec4 bd = active_t ? sel_blue_border : col_border_hi;
            ui.rect_rounded(bx_t, tb_y, sq, tb_h, 7.0f * sc, bg, bd, 1.0f * sc);
            ui.icon(ic, bx_t + sq * 0.5f, tb_y + tb_h * 0.5f, 16.0f * sc, active_t ? col_ink : col_text);
            bx_t += sq + 7.0f * sc;
            return hov && ui_lmb_press;
        };
        tutorial_.register_anchor("toolbar.move", {bx_t, tb_y, 40.0f * sc, tb_h});
        if (tool_sq(renderer::UiIcon::Move,   gizmo_mode == GizmoMode::Move   && !mesh_edit.active, "Move Tool [W]"))   { if (mesh_edit.active) exit_mesh_edit_mode(); gizmo_mode = GizmoMode::Move; }
        tutorial_.register_anchor("toolbar.rotate", {bx_t, tb_y, 40.0f * sc, tb_h});
        if (tool_sq(renderer::UiIcon::Rotate, gizmo_mode == GizmoMode::Rotate && !mesh_edit.active, "Rotate Tool [E]")) { if (mesh_edit.active) exit_mesh_edit_mode(); gizmo_mode = GizmoMode::Rotate; }
        tutorial_.register_anchor("toolbar.scale", {bx_t, tb_y, 40.0f * sc, tb_h});
        if (tool_sq(renderer::UiIcon::Scale,  gizmo_mode == GizmoMode::Scale  && !mesh_edit.active, "Scale Tool [R]"))  { if (mesh_edit.active) exit_mesh_edit_mode(); gizmo_mode = GizmoMode::Scale; }
        bx_t += 6.0f * sc;
        // UE-style transform snaps: [toggle | value v] for Move grid, Rotation angle and Scale step.
        // Left part toggles the snap, right part opens the value menu (rendered in 11_ui_menus_statusbar).
        snap_menu_hit_ = false;
        auto snap_group = [&](renderer::UiIcon ic, bool& enabled, const std::string& value, int menu_id,
                              std::string_view tip_toggle) {
            const f32 tw_ = 32.0f * sc;
            const f32 vw_ = std::max(40.0f * sc, ui.measure_text(value, theme.font_label * sc) + 26.0f * sc);
            const f32 gw_ = tw_ + vw_;
            const bool menu_open = (open_snap_menu_ == menu_id);
            const bool hov_t = !panel_input_blocked && mx >= bx_t && mx <= bx_t + tw_ && my >= tb_y && my <= tb_y + tb_h;
            const bool hov_v = !panel_input_blocked && mx > bx_t + tw_ && mx <= bx_t + gw_ && my >= tb_y && my <= tb_y + tb_h;
            ui.rect_rounded(bx_t, tb_y, gw_, tb_h, theme.radius_md * sc, col_card, enabled ? col_accent : col_border_hi, 1.0f * sc);
            if (enabled) ui.rect_rounded(bx_t + 1.0f * sc, tb_y + 1.0f * sc, tw_ - 1.0f * sc, tb_h - 2.0f * sc,
                                         theme.radius_md * sc, renderer::ui_tint(col_card, col_accent, hov_t ? 0.42f : 0.32f));
            else if (hov_t) ui.rect_rounded(bx_t + 1.0f * sc, tb_y + 1.0f * sc, tw_ - 1.0f * sc, tb_h - 2.0f * sc,
                                            theme.radius_md * sc, col_card_hi);
            if (hov_v || menu_open) ui.rect_rounded(bx_t + tw_, tb_y + 1.0f * sc, vw_ - 1.0f * sc, tb_h - 2.0f * sc,
                                                    theme.radius_md * sc, col_card_hi);
            ui.rect(bx_t + tw_, tb_y + 6.0f * sc, 1.0f * sc, tb_h - 12.0f * sc, col_border_hi);
            ui.icon(ic, bx_t + tw_ * 0.5f, tb_y + tb_h * 0.5f, 15.0f * sc, enabled ? col_text : col_muted);
            const f32 vfs = theme.font_label * sc;
            ui.text(bx_t + tw_ + 8.0f * sc, renderer::ui_centered_axis(tb_y, tb_h, vfs) - 1.0f * sc, value, vfs, enabled ? col_text : col_muted);
            ui.icon(renderer::UiIcon::ChevronDown, bx_t + gw_ - 10.0f * sc, tb_y + tb_h * 0.5f, 9.0f * sc, col_muted);
            (void)tip_toggle; // the toolbar draws before the shared UiCtx (no tooltip channel yet)
            if (hov_t && ui_lmb_press) enabled = !enabled;
            if (hov_v && ui_lmb_press) {
                open_snap_menu_ = menu_open ? -1 : menu_id;
                snap_menu_x_ = bx_t + tw_;
                snap_menu_y_ = tb_y + tb_h + 4.0f * sc;
                snap_menu_hit_ = true;
                open_vp_menu_ = -1;
                open_top_menu_ = -1;
            }
            bx_t += gw_ + 6.0f * sc;
        };
        snap_group(renderer::UiIcon::Snap, snap_enabled, std::format("{:g} m", snap_step), 0, "Grid snap for Move");
        snap_group(renderer::UiIcon::Rotate, rot_snap_enabled, std::format("{:g} deg", rot_snap_deg), 1,
                   "Angle snap for Rotate (Ctrl forces it while dragging)");
        snap_group(renderer::UiIcon::Scale, scale_snap_enabled, std::format("{:g}", scale_snap_step), 2, "Step snap for Scale");
        bx_t += 2.0f * sc;
        {
            const f32 sfs = 11.5f * sc;
            const f32 dot_r = 3.5f * sc;
            const f32 dot_gap = 6.0f * sc;
            const f32 tw_s = ui.measure_text("SurfSnap", sfs);
            const f32 content_w = dot_r * 2.0f + dot_gap + tw_s;
            const f32 sw_s = std::max(78.0f * sc, content_w + 18.0f * sc);
            const bool hov_s = (!panel_input_blocked && mx >= bx_t && mx <= bx_t + sw_s && my >= tb_y && my <= tb_y + tb_h);
            const Vec4 sbg = surface_snap_enabled
                ? (hov_s ? renderer::ui_tint(col_card_hi, col_green, 0.34f) : renderer::ui_tint(col_card, col_green, 0.24f))
                : (hov_s ? col_card_hi : col_card);
            const Vec4 sbd = surface_snap_enabled ? col_green : col_border_hi;
            ui.rect_rounded(bx_t, tb_y, sw_s, tb_h, 7.0f * sc, sbg, sbd, 1.0f * sc);
            const f32 content_x = renderer::ui_centered_axis(bx_t, sw_s, content_w);
            ui.circle_filled(content_x + dot_r, tb_y + tb_h * 0.5f, dot_r, surface_snap_enabled ? col_green : col_muted, 10);
            ui.text(content_x + dot_r * 2.0f + dot_gap, renderer::ui_centered_axis(tb_y, tb_h, sfs) - 1.0f * sc,
                    "SurfSnap", sfs, surface_snap_enabled ? col_text : col_muted);
            if (hov_s && ui_lmb_press) {
                surface_snap_enabled = !surface_snap_enabled;
                toast(surface_snap_enabled
                          ? "Surface Contact Lock ON (Zero Penetration | Hold Alt to Bypass)"
                          : "Surface Contact Lock OFF");
            }
            bx_t += sw_s + 8.0f * sc;
        }
        // Smart Retopo chip: opens the floating Retopology menu (works without Edit Mode).
        if constexpr (!kCompactToolbar) if (bx_t + 70.0f * sc + (3.0f * 26.0f + 9.0f + 6.0f) * sc + (94.0f + 58.0f) * sc + 276.0f * sc + 18.0f * sc <=
            W - (104.0f + 78.0f + 88.0f + 44.0f) * sc) {
            const f32 rfs = 11.5f * sc;
            const f32 rw_ = 62.0f * sc;
            const bool hov_r = !panel_input_blocked && mx >= bx_t && mx <= bx_t + rw_ && my >= tb_y && my <= tb_y + tb_h;
            const bool on_r = win_retopo_.open;
            const Vec4 rbg = on_r ? (hov_r ? renderer::ui_tint(col_card_hi, col_green, 0.34f) : renderer::ui_tint(col_card, col_green, 0.24f))
                                  : (hov_r ? col_card_hi : col_card);
            ui.rect_rounded(bx_t, tb_y, rw_, tb_h, 7.0f * sc, rbg, on_r ? col_green : col_border_hi, 1.0f * sc);
            ui.text(renderer::ui_centered_axis(bx_t, rw_, ui.measure_text("Retopo", rfs)),
                    renderer::ui_centered_axis(tb_y, tb_h, rfs) - 1.0f * sc, "Retopo",
                    rfs, on_r ? col_text : col_muted);
            if (hov_r && ui_lmb_press) {
                if (win_retopo_.open) win_retopo_.open = false; else open_retopo_window();
            }
            bx_t += rw_ + 8.0f * sc;
        }
        // Global axis lock chips: X / Y / Z (one = axis, two = plane XY / XZ / YZ). Hotkeys: X / Y / Z, Shift+X / Y / Z.
        // Only drawn when it leaves room for Sun / Cloud / SGB + the centred workspace switcher (never push it off-screen).
        if constexpr (!kCompactToolbar) if (bx_t + (3.0f * 26.0f + 9.0f + 6.0f) * sc + (94.0f + 58.0f) * sc + 276.0f * sc + 18.0f * sc <=
            W - (104.0f + 78.0f + 88.0f + 44.0f) * sc) {
            const f32 cw_ = 26.0f * sc;
            const Vec4 axc[3] = {Vec4{0.96f, 0.30f, 0.32f, 1.0f}, Vec4{0.26f, 0.88f, 0.44f, 1.0f}, Vec4{0.30f, 0.62f, 1.00f, 1.0f}};
            const char* axn[3] = {"X", "Y", "Z"};
            for (int ai = 0; ai < 3; ++ai) {
                const int ib = kUiAxis[ai]; // UI X / Y / Z -> internal bit
                const bool on_ = (axis_lock_mask_ >> ib) & 1;
                const bool hov_a = !panel_input_blocked && mx >= bx_t && mx <= bx_t + cw_ && my >= tb_y && my <= tb_y + tb_h;
                const Vec4 abg = on_ ? renderer::ui_tint(col_card, axc[ai], hov_a ? 0.55f : 0.42f)
                                     : (hov_a ? col_card_hi : col_card);
                ui.rect_rounded(bx_t, tb_y, cw_, tb_h, 7.0f * sc, abg, on_ ? axc[ai] : col_border_hi, 1.0f * sc);
                const f32 fs_a = 13.0f * sc;
                ui.text(bx_t + (cw_ - ui.measure_text(axn[ai], fs_a)) * 0.5f, tb_y + (tb_h - fs_a) * 0.5f, axn[ai], fs_a,
                        on_ ? col_text : col_muted);
                if (hov_a) {
                    if (ui_lmb_press) {
                        axis_lock_mask_ ^= static_cast<u8>(1u << ib);
                        if ((axis_lock_mask_ & 7) == 7) axis_lock_mask_ = 0;
                        toast(axis_lock_mask_ ? std::string("Axis lock: ") + axis_lock_label() : std::string("Axis lock: Free"));
                    }
                }
                bx_t += cw_ + 3.0f * sc;
            }
            bx_t += 6.0f * sc;
        }
        bx_t += 4.0f * sc;
        if (tool_sq(renderer::UiIcon::Sun, inspector_tab == InspectorTab::Lighting, "Lighting & Sun Studio")) { sync_tab(InspectorTab::Lighting); }
        if constexpr (!kCompactToolbar) if (tool_sq(renderer::UiIcon::Cloud, win_wind_env_.open, "Toggle Floating World Environment & Wind Studio")) {
            win_wind_env_.open = !win_wind_env_.open;
            if (win_wind_env_.open) {
                win_wind_env_.minimized = false;
                win_wind_env_.z_order = ++floating_z_counter_;
            }
        }
        // Smart Contextual Building Tool (SGB) Pill
        if (!kCompactToolbar) {
            const f32 sgb_w = 52.0f * sc;
            const bool hov_sgb = (mx >= bx_t && mx <= bx_t + sgb_w && my >= tb_y && my <= tb_y + tb_h);
            const Vec4 cyan{0.25f, 0.88f, 1.0f, 1.0f};
            const Vec4 sbg = sgb_active_
                ? (hov_sgb ? renderer::ui_tint(col_card_hi, cyan, 0.36f) : renderer::ui_tint(col_card, cyan, 0.26f))
                : (hov_sgb ? col_card_hi : col_card);
            ui.rect_rounded(bx_t, tb_y, sgb_w, tb_h, 7.0f * sc, sbg, sgb_active_ ? cyan : col_border_hi, 1.0f * sc);
            ui.circle_filled(bx_t + 11.0f * sc, tb_y + tb_h * 0.5f, 3.4f * sc, sgb_active_ ? cyan : col_muted, 10);
            ui.text(bx_t + 19.0f * sc, tb_y + (tb_h - 11.5f * sc) * 0.5f, "SGB", 11.5f * sc, sgb_active_ ? col_text : col_muted);
            if (hov_sgb && ui_lmb_press) {
                sgb_active_ = !sgb_active_;
                if (sgb_active_) {
                    mesh_edit.active = false;
                    if (sgb_bp_.nodes.empty()) {
                        sgb_mode_ = SgbSubMode::DrawFootprint;
                        toast("SGB Tool ON — Click ground to draw footprint or click 'Quick 6x5m'");
                    } else {
                        toast("SGB Tool ON — Smart Building & Inserts active");
                    }
                } else {
                    toast("SGB Tool OFF");
                }
            }
            bx_t += sgb_w + 6.0f * sc;
            // Dedicated Kinetic Particle Emitter quick-create pill right in the main Toolbar!
            const f32 em_w = 78.0f * sc;
            const bool em_sel = (selected >= 0 && selected < static_cast<int>(entities.size()) &&
                                 entities[static_cast<usize>(selected)].kind == EntityKind::RigidEmitter);
            const bool hov_em = (mx >= bx_t && mx <= bx_t + em_w && my >= tb_y && my <= tb_y + tb_h);
            const Vec4 indigo{0.44f, 0.52f, 1.00f, 1.0f};
            const Vec4 ebg = em_sel
                ? (hov_em ? renderer::ui_tint(col_card_hi, indigo, 0.36f) : renderer::ui_tint(col_card, indigo, 0.26f))
                : (hov_em ? col_card_hi : col_card);
            ui.rect_rounded(bx_t, tb_y, em_w, tb_h, 7.0f * sc, ebg, em_sel ? indigo : col_border_hi, 1.0f * sc);
            // Clean 4-dot particle burst icon
            const f32 ecx = bx_t + 12.5f * sc, ecy = tb_y + tb_h * 0.5f;
            const Vec4 eic = em_sel ? indigo : Vec4{0.34f, 0.88f, 1.00f, 0.95f};
            ui.circle_filled(ecx, ecy, 2.2f * sc, eic, 8);
            ui.circle_filled(ecx - 4.0f * sc, ecy - 3.6f * sc, 1.4f * sc, eic, 6);
            ui.circle_filled(ecx + 4.0f * sc, ecy - 3.2f * sc, 1.4f * sc, eic, 6);
            ui.circle_filled(ecx - 3.6f * sc, ecy + 3.6f * sc, 1.4f * sc, eic, 6);
            ui.circle_filled(ecx + 3.8f * sc, ecy + 3.4f * sc, 1.4f * sc, eic, 6);
            ui.text(bx_t + 22.0f * sc, tb_y + (tb_h - 11.5f * sc) * 0.5f, "Particles", 11.5f * sc, (em_sel || hov_em) ? col_text : col_muted);
            if (hov_em && ui_lmb_press) {
                const Vec3 fwd_e = math::normalize(cam.target - cam.position);
                Vec3 p = cam.position + Vec3{fwd_e.x, 0.0f, fwd_e.z} * 4.8f;
                p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) : 0.0f;
                spawn_particle_emitter_pro(world, p);
                sync_tab(InspectorTab::Object);
            }
            bx_t += em_w + 6.0f * sc;
        }

        // ---- 4-MODE AAA WORKSPACE SWITCHER [Scene | Blueprint | Anim | Debug] + RESPONSIVE QUICK-STUDIOS TOOL STRIP
        {
            const f32 imp_w_r = 104.0f * sc;
            const f32 hdri_w_r = 78.0f * sc;
            const f32 mute_w_r = 88.0f * sc;
            const f32 learn_w_r = 82.0f * sc;
            f32 right_block_x = W - (imp_w_r + hdri_w_r + mute_w_r + learn_w_r + 12.0f * sc + 8.0f * sc * 3.0f);
            const usize n_tasks_r = active_task_count();
            if (n_tasks_r > 0) {
                const std::string tlbl_r = std::format("Tasks ({})", n_tasks_r);
                right_block_x -= (ui.measure_text(tlbl_r, 12.0f * sc) + 22.0f * sc + 8.0f * sc);
            }

            const f32 ws_tot_w = 248.0f * sc;
            const f32 ws_x0 = bx_t + 8.0f * sc;
            f32 tools_x0 = ws_x0;
            if (ws_x0 + ws_tot_w < right_block_x - 8.0f * sc) {
                ui.rect_rounded(ws_x0, tb_y, ws_tot_w, tb_h, 7.0f * sc, col_well, col_border, 1.0f * sc);
                static constexpr std::array<std::string_view, 4> kWsNames = {"Scene", "Blueprint", "Anim", "Debug"};
                const Vec4 ws_cols[4] = {col_accent, col_green, theme.domain_camera, col_amber};
                const f32 seg_w = (ws_tot_w - 6.0f * sc) * 0.25f;
                for (int wi = 0; wi < 4; ++wi) {
                    const f32 sx = ws_x0 + 3.0f * sc + static_cast<f32>(wi) * seg_w;
                    const bool active = (workspace_mode_ == wi);
                    const bool hov_w = (mx >= sx && mx <= sx + seg_w && my >= tb_y + 2.0f * sc && my <= tb_y + tb_h - 2.0f * sc);
                    if (active || hov_w) {
                        ui.rect_rounded(sx, tb_y + 2.0f * sc, seg_w, tb_h - 4.0f * sc, 5.0f * sc,
                                        active ? renderer::ui_tint(col_card, ws_cols[wi], 0.30f) : col_card_hi,
                                        active ? ws_cols[wi] : col_border, 1.0f * sc);
                    }
                    const f32 lw = ui.measure_text(kWsNames[static_cast<usize>(wi)], 11.0f * sc);
                    ui.text(sx + (seg_w - lw) * 0.5f, tb_y + (tb_h - 11.0f * sc) * 0.5f,
                            kWsNames[static_cast<usize>(wi)], 11.0f * sc, active ? col_text : (hov_w ? col_text : col_muted));
                    if (hov_w && ui_lmb_press) {
                        workspace_mode_ = wi;
                        exit_dock_tab_isolate(false);
                        viewport_maximized = false;
                        close_docked_tools();
                        if (wi == 0) {
                            // Scene Mode: Viewport Priority!
                            left_panel_open = true;
                            right_panel_open = true;
                            content_browser_open = true;
                            show_output_log = false;
                            active_dock_tab_ = -1;
                            dock_left_w = 248.0f;
                            dock_right_w = 312.0f;
                            dock_bottom_h = 200.0f;
                            toast("Workspace -> Scene Mode (Viewport Priority)");
                        } else if (wi == 1) {
                            // Blueprint Mode: Spacious Pawn Node Graph + Viewport Split, auto-collapse right Inspector!
                            left_panel_open = true;
                            right_panel_open = false;
                            content_browser_open = false;
                            dock_left_w = 228.0f;
                            dock_split_ratio_ = 0.42f;
                            pawn_ui_.active_tab = 0;
                            pawn_ui_.show_palette = true;
                            pawn_ui_.show_telemetry = false;
                            open_pawn_studio(true);
                            toast("Workspace -> Blueprint Mode (Wide Node Canvas)");
                        } else if (wi == 2) {
                            // Animation Mode: Viewport + Inspector + Timeline. Nothing else (character tools stay in Blueprint / Window menu).
                            left_panel_open = true;
                            right_panel_open = true;
                            content_browser_open = true;
                            show_output_log = false;
                            active_dock_tab_ = -1;
                            dock_bottom_h = 230.0f;
                            toast("Workspace -> Animation (Timeline)  |  K = key, Space = play");
                        } else {
                            // Debug Mode: Viewport + Live CPU/GPU Profiler & Logic Debugger Split + Output Log!
                            left_panel_open = true;
                            right_panel_open = false;
                            content_browser_open = true;
                            show_output_log = true;
                            dock_split_ratio_ = 0.48f;
                            dock_bottom_h = 200.0f;
                            open_profiler_debugger(true);
                            toast("Workspace -> Debug Mode (Live Profiler, Logic Debugger & Output Log)");
                        }
                    }
                }
                tools_x0 = ws_x0 + ws_tot_w + 10.0f * sc;
            }

            // Fill remaining toolbar span [tools_x0 .. right_block_x - 10*sc] with 1-click Studio Tools!
            // Any tools that don't fit on smaller resolutions automatically fold into a [+N v] overflow button.
            struct QuickToolBtn {
                const char* label;
                const char* tooltip;
                bool is_open;
                Vec4 color;
            };
            const Vec4 col_cyan_t{0.25f, 0.82f, 0.96f, 1.0f};
            const Vec4 col_pink_t{0.96f, 0.44f, 0.72f, 1.0f};
            const Vec4 col_orange_t{0.98f, 0.56f, 0.24f, 1.0f};
            const std::array<QuickToolBtn, 16> qtools = {{
                {"UI",       "Game UI Studio (HTML / HUD / Notify)",       win_game_ui_studio_.open,    col_cyan_t},
                {"Mat",      "PBR Material Graph Studio",                  win_mat_graph_.open,         col_orange_t},
                {"Rig",      "Smart Rig Studio (Auto-Rig & Bones)",        win_rig_studio_.open,        theme.domain_camera},
                {"Retarget", "Smart Retarget Studio (A <-> T Pose)",       win_pawn_studio_.open && pawn_ui_.active_tab == 6, col_cyan_t},
                {"FX",       "Particle FX Studio (.nova.fx.json)",         win_particle_fx_studio_.open,col_pink_t},
                {"Blast",    "Explosion Studio (3D GPU Fluid & Blast)",    win_explosion_studio_.open,  col_danger},
                {"Fracture", "Fracture Studio (.nfrac & Debug)",           win_fracture_studio_.open,   col_amber},
                {"Cutscene", "Cutscene Sequencer (.nova.cutscene.json)",   win_cutscene_sequencer_.open,theme.domain_camera},
                {"Wiring",   "Level Wiring (Event Wiring Graph)",          win_level_wiring_.open,      col_green},
                {"Grid",     "Grid Material Box Studio (PBR)",             win_grid_box_studio_.open,   col_accent},
                {"Env",      "World Env & Wind (Float)",                   win_wind_env_.open,          col_cyan_t},
                {"Forces",   "View / Forces Overlay (Float)",              win_view_forces_.open,       col_cyan_t},
                {"Stream",   "World Partition & Streaming (LOD/Occ)",      win_world_streaming_.open,   col_green},
                {"Loc",      "Localization Studio (.nova.loc.json)",       win_localization_studio_.open,col_accent},
                {"Pawn",     "Pawn Blueprint Studio (TPS/FPS)",            win_pawn_studio_.open,       col_green},
                {"Prof",     "Profiler & Logic Debugger (CPU/GPU/BP)",     win_profiler_debugger_.open, col_amber},
            }};
            auto invoke_qtool = [&](int qi) {
                switch (qi) {
                case 0: if (win_game_ui_studio_.open) close_dock_tab(12); else open_game_ui_studio(false); break;
                case 1: if (win_mat_graph_.open) win_mat_graph_.open = false; else open_material_graph_for_selected(&world); break;
                case 2: if (win_rig_studio_.open) win_rig_studio_.open = false; else open_rig_studio(); break;
                case 3: open_smart_retarget_studio(true); break;
                case 4: if (win_particle_fx_studio_.open) close_dock_tab(16); else open_particle_fx_studio(dock_split_mode_); break;
                case 5: if (win_explosion_studio_.open) close_dock_tab(13); else open_explosion_studio(false); break;
                case 6: if (win_fracture_studio_.open) close_dock_tab(6); else open_fracture_studio(false); break;
                case 7: if (win_cutscene_sequencer_.open) close_dock_tab(17); else open_cutscene_sequencer(dock_split_mode_); break;
                case 8: if (win_level_wiring_.open) close_dock_tab(14); else open_level_wiring(false); break;
                case 9: if (win_grid_box_studio_.open) close_dock_tab(7); else open_grid_box_studio(false); break;
                case 10:
                    win_wind_env_.open = !win_wind_env_.open;
                    if (win_wind_env_.open) { win_wind_env_.minimized = false; win_wind_env_.z_order = ++floating_z_counter_; }
                    break;
                case 11:
                    win_view_forces_.open = !win_view_forces_.open;
                    if (win_view_forces_.open) { win_view_forces_.minimized = false; win_view_forces_.z_order = ++floating_z_counter_; }
                    break;
                case 12: if (win_world_streaming_.open) close_dock_tab(19); else open_world_streaming_studio(dock_split_mode_); break;
                case 13: if (win_localization_studio_.open) close_dock_tab(18); else open_localization_studio(dock_split_mode_); break;
                case 14: if (win_pawn_studio_.open) close_dock_tab(4); else open_pawn_studio(dock_split_mode_); break;
                case 15: if (win_profiler_debugger_.open) close_dock_tab(15); else open_profiler_debugger(dock_split_mode_); break;
                default: break;
                }
            };

            const f32 tools_max_x = right_block_x - 10.0f * sc;
            const f32 avail_w = tools_max_x - tools_x0;
            const f32 qfs = 10.8f * sc;
            const f32 qgap = 3.0f * sc;
            const f32 qpad = 3.0f * sc;
            const f32 arr_w = 19.0f * sc;
            const f32 menu_w = 22.0f * sc;
            tools_overflow_opened_this_frame_ = false;

            if (avail_w >= 84.0f * sc) {
                std::array<f32, 16> widths{};
                f32 content_w = 0.0f;
                for (usize qi = 0; qi < qtools.size(); ++qi) {
                    widths[qi] = ui.measure_text(qtools[qi].label, qfs) + 19.0f * sc;
                    content_w += widths[qi] + (qi > 0 ? qgap : 0.0f);
                }
                const f32 all_fit_w = content_w + qpad * 2.0f;
                const bool scrollable = (all_fit_w > avail_w);
                const f32 strip_w = scrollable ? avail_w : all_fit_w;

                // Container pill holding the Quick-Studios horizontal scroll strip
                ui.rect_rounded(tools_x0, tb_y, strip_w, tb_h, 7.0f * sc, col_well, col_border, 1.0f * sc);

                const f32 qt_x0 = scrollable ? (tools_x0 + qpad + arr_w + qgap) : (tools_x0 + qpad);
                const f32 qt_x1 = scrollable ? (tools_x0 + strip_w - qpad - arr_w - menu_w - qgap * 2.0f)
                                             : (tools_x0 + strip_w - qpad);
                const f32 qt_w = std::max(24.0f * sc, qt_x1 - qt_x0);
                const f32 max_scroll = scrollable ? std::max(0.0f, content_w - qt_w) : 0.0f;

                // Horizontal scroll interactions: Mouse Wheel + MMB Drag + Smooth Exponential Easing!
                const bool over_strip = !popup_modal && (mx >= tools_x0 && mx <= tools_x0 + strip_w && my >= tb_y && my <= tb_y + tb_h);
                if (scrollable && over_strip) {
                    const f32 whl = input.wheel_delta();
                    if (std::abs(whl) > 0.001f) {
                        qtool_scroll_target_x_ -= whl * 110.0f * sc;
                    }
                    if (input.was_pressed(platform::MouseButton::Middle)) {
                        qtool_drag_scroll_ = true;
                        qtool_drag_start_mx_ = mx;
                        qtool_drag_start_sx_ = qtool_scroll_target_x_;
                    }
                }
                if (qtool_drag_scroll_) {
                    if (input.is_down(platform::MouseButton::Middle)) {
                        qtool_scroll_target_x_ = qtool_drag_start_sx_ - (mx - qtool_drag_start_mx_);
                        qtool_scroll_x_ = std::clamp(qtool_scroll_target_x_, 0.0f, max_scroll);
                    } else {
                        qtool_drag_scroll_ = false;
                    }
                }
                qtool_scroll_target_x_ = std::clamp(qtool_scroll_target_x_, 0.0f, max_scroll);
                if (!scrollable) {
                    qtool_scroll_x_ = 0.0f;
                    qtool_scroll_target_x_ = 0.0f;
                } else {
                    qtool_scroll_x_ += (qtool_scroll_target_x_ - qtool_scroll_x_) * 0.24f;
                    if (std::abs(qtool_scroll_target_x_ - qtool_scroll_x_) < 0.35f) qtool_scroll_x_ = qtool_scroll_target_x_;
                }

                // Left [<] and Right [>] horizontal scroll buttons + [v] All-Tools dropdown
                if (scrollable) {
                    const f32 lx_b = tools_x0 + qpad;
                    const f32 rx_b = qt_x1 + qgap;
                    const f32 mv_x = rx_b + arr_w + qgap;
                    const bool can_l = (qtool_scroll_target_x_ > 1.0f);
                    const bool can_r = (qtool_scroll_target_x_ < max_scroll - 1.0f);
                    const bool hov_l = !popup_modal && (mx >= lx_b && mx <= lx_b + arr_w && my >= tb_y + 2.0f * sc && my <= tb_y + tb_h - 2.0f * sc);
                    const bool hov_r = !popup_modal && (mx >= rx_b && mx <= rx_b + arr_w && my >= tb_y + 2.0f * sc && my <= tb_y + tb_h - 2.0f * sc);
                    const bool hov_m = !popup_modal && (mx >= mv_x && mx <= mv_x + menu_w && my >= tb_y + 2.0f * sc && my <= tb_y + tb_h - 2.0f * sc);

                    ui.rect_rounded(lx_b, tb_y + 2.0f * sc, arr_w, tb_h - 4.0f * sc, 5.0f * sc,
                                    (hov_l && can_l) ? col_card_hi : col_card,
                                    (hov_l && can_l) ? col_accent : col_border, 1.0f * sc);
                    ui.text(lx_b + (arr_w - ui.measure_text("<", qfs)) * 0.5f, tb_y + (tb_h - qfs) * 0.5f, "<", qfs,
                            can_l ? (hov_l ? col_text : col_accent) : col_disabled);
                    if (hov_l && ui_lmb_press && can_l) {
                        qtool_scroll_target_x_ = std::max(0.0f, qtool_scroll_target_x_ - std::max(140.0f * sc, qt_w * 0.55f));
                    }

                    ui.rect_rounded(rx_b, tb_y + 2.0f * sc, arr_w, tb_h - 4.0f * sc, 5.0f * sc,
                                    (hov_r && can_r) ? col_card_hi : col_card,
                                    (hov_r && can_r) ? col_accent : col_border, 1.0f * sc);
                    ui.text(rx_b + (arr_w - ui.measure_text(">", qfs)) * 0.5f, tb_y + (tb_h - qfs) * 0.5f, ">", qfs,
                            can_r ? (hov_r ? col_text : col_accent) : col_disabled);
                    if (hov_r && ui_lmb_press && can_r) {
                        qtool_scroll_target_x_ = std::min(max_scroll, qtool_scroll_target_x_ + std::max(140.0f * sc, qt_w * 0.55f));
                    }

                    ui.rect_rounded(mv_x, tb_y + 2.0f * sc, menu_w, tb_h - 4.0f * sc, 5.0f * sc,
                                    show_tools_overflow_menu_ ? col_selected : (hov_m ? col_card_hi : col_card),
                                    (show_tools_overflow_menu_ || hov_m) ? col_accent : col_border, 1.0f * sc);
                    ui.text(mv_x + (menu_w - ui.measure_text("v", qfs)) * 0.5f, tb_y + (tb_h - qfs) * 0.5f, "v", qfs,
                            (show_tools_overflow_menu_ || hov_m) ? col_text : col_muted);
                    if (hov_m && ui_lmb_press) {
                        show_tools_overflow_menu_ = !show_tools_overflow_menu_;
                        tools_overflow_opened_this_frame_ = show_tools_overflow_menu_;
                        tools_overflow_pos_ = {std::min(mv_x - 190.0f * sc, W - 248.0f * sc), tb_y + tb_h + 4.0f * sc};
                        tools_overflow_first_idx_ = 0; // Show full 15-tool jump menu!
                    }
                } else {
                    show_tools_overflow_menu_ = false;
                }

                // Scissored Horizontal Scrolling Tool Pills (ALL 15 tools accessible smoothly!)
                ui.push_clip(qt_x0, tb_y + 1.0f * sc, qt_w, tb_h - 2.0f * sc);
                f32 qx = qt_x0 - qtool_scroll_x_;
                int hov_q_idx = -1;
                f32 hov_q_cx = 0.0f;
                const bool in_vp = !popup_modal && (mx >= qt_x0 && mx <= qt_x1 && my >= tb_y + 2.0f * sc && my <= tb_y + tb_h - 2.0f * sc);
                for (int qi = 0; qi < static_cast<int>(qtools.size()); ++qi) {
                    const auto& qt = qtools[static_cast<usize>(qi)];
                    const f32 qw = widths[static_cast<usize>(qi)];
                    if (qx + qw >= qt_x0 - 2.0f && qx <= qt_x1 + 2.0f) {
                        const bool hov_q = in_vp && (mx >= qx && mx <= qx + qw);
                        if (hov_q) { hov_q_idx = qi; hov_q_cx = std::clamp(qx + qw * 0.5f, qt_x0, qt_x1); }
                        if (qt.is_open || hov_q) {
                            ui.rect_rounded(qx, tb_y + 2.0f * sc, qw, tb_h - 4.0f * sc, 5.0f * sc,
                                            qt.is_open ? renderer::ui_tint(col_card, qt.color, hov_q ? 0.36f : 0.26f) : col_card_hi,
                                            qt.is_open ? qt.color : col_border_hi, 1.0f * sc);
                        }
                        ui.circle_filled(qx + 7.0f * sc, tb_y + tb_h * 0.5f, qt.is_open ? 3.2f * sc : 2.5f * sc,
                                         qt.is_open ? qt.color : renderer::ui_alpha(qt.color, hov_q ? 0.95f : 0.68f), 10);
                        ui.text(qx + 13.5f * sc, tb_y + (tb_h - qfs) * 0.5f, qt.label, qfs,
                                qt.is_open ? col_text : (hov_q ? col_text : col_muted));
                        if (hov_q && ui_lmb_press) {
                            invoke_qtool(qi);
                        }
                    }
                    qx += qw + qgap;
                }
                ui.pop_clip();

                // Sleek 2px horizontal scroll progress indicator along bottom of scrollable strip
                if (scrollable && max_scroll > 1.0f) {
                    const f32 track_y = tb_y + tb_h - 2.5f * sc;
                    const f32 thumb_w = std::max(24.0f * sc, qt_w * (qt_w / std::max(content_w, 1.0f)));
                    const f32 thumb_x = qt_x0 + (qt_w - thumb_w) * (qtool_scroll_x_ / max_scroll);
                    ui.rect_rounded(qt_x0, track_y, qt_w, 1.8f * sc, 1.0f * sc, renderer::ui_alpha(col_border, 0.45f));
                    ui.rect_rounded(thumb_x, track_y, thumb_w, 1.8f * sc, 1.0f * sc, renderer::ui_alpha(col_accent, 0.85f));
                }

                // Defer crisp hover tooltip to top overlay pass (11_ui_menus_statusbar.inl) so it draws ABOVE all panels!
                qtool_hover_tip_ = nullptr;
                if (hov_q_idx >= 0 && !show_tools_overflow_menu_) {
                    qtool_hover_tip_ = qtools[static_cast<usize>(hov_q_idx)].tooltip;
                    qtool_hover_pos_ = {hov_q_cx, tb_y + tb_h + 4.0f * sc};
                    qtool_hover_col_ = qtools[static_cast<usize>(hov_q_idx)].color;
                }
            } else {
                qtool_hover_tip_ = nullptr;
            }
        }

        // Right-side Quick Action Buttons in Toolbar: [Mute Sound] + [HDRI] + [+ Import 3D] & [Tasks Badge]
        {
            const f32 imp_w = 104.0f * sc;
            const f32 imp_x = W - imp_w - 12.0f * sc;
            if (imp_x > bx_t + 8.0f * sc) {
                tutorial_.register_anchor("toolbar.import", {imp_x, tb_y, imp_w, tb_h});
                const bool hov = (mx >= imp_x && mx <= imp_x + imp_w && my >= tb_y && my <= tb_y + tb_h);
                ui.rect_rounded(imp_x, tb_y, imp_w, tb_h, 7.0f * sc, hov ? col_card_hi : col_card, col_border_hi, 1.0f * sc);
                ui.icon(renderer::UiIcon::Import, imp_x + 17.0f * sc, tb_y + tb_h * 0.5f, 14.0f * sc, col_accent);
                ui.text(imp_x + 31.0f * sc, tb_y + (tb_h - 13.0f * sc) * 0.5f, "Import 3D", 13.0f * sc, col_text);
                if (hov && ui_lmb_press) spawn_model_files(open_model_files_dialog());
            }

            // One-click 360 HDRI Light Studio Button right next to Import 3D! (LMB = Open Studio, RMB = Quick Import .hdr/.exr)
            const f32 hdri_w = 78.0f * sc;
            const f32 hdri_x = imp_x - hdri_w - 8.0f * sc;
            if (hdri_x > bx_t + 8.0f * sc) {
                tutorial_.register_anchor("toolbar.hdri", {hdri_x, tb_y, hdri_w, tb_h});
                const bool hdri_on = win_hdri_studio_.open || world.has_hdri_environment();
                const bool hov = (mx >= hdri_x && mx <= hdri_x + hdri_w && my >= tb_y && my <= tb_y + tb_h);
                const Vec4 hbg = hdri_on
                    ? renderer::ui_tint(hov ? col_card_hi : col_card, col_amber, hov ? 0.30f : 0.22f)
                    : (hov ? col_card_hi : col_card);
                ui.rect_rounded(hdri_x, tb_y, hdri_w, tb_h, 7.0f * sc, hbg, win_hdri_studio_.open ? col_amber : (hdri_on ? col_accent : col_border_hi), 1.0f * sc);
                ui.icon(renderer::UiIcon::Sun, hdri_x + 15.0f * sc, tb_y + tb_h * 0.5f, 13.5f * sc, hdri_on ? col_amber : col_accent);
                ui.text(hdri_x + 29.0f * sc, tb_y + (tb_h - 13.0f * sc) * 0.5f, "HDRI", 13.0f * sc, col_text);
                if (hov && ui_lmb_press) {
                    if (win_hdri_studio_.open && active_dock_tab_ == 5) {
                        close_dock_tab(5);
                    } else {
                        open_hdri_studio(true);
                    }
                } else if (hov && input.was_pressed(platform::MouseButton::Right)) {
                    const auto p = open_hdri_file_dialog();
                    if (!p.empty()) {
                        open_hdri_studio(true);
                        (void)import_external_base_into_hdri_studio(p);
                    }
                }
            }

            // Mute / Unmute Master Sound Button (instantly silences WASAPI audio engine!)
            const f32 mute_w = 88.0f * sc;
            const f32 mute_x = hdri_x - mute_w - 8.0f * sc;
            if (mute_x > bx_t + 8.0f * sc) {
                const bool muted = !sfx_enabled_;
                const bool hov = (mx >= mute_x && mx <= mute_x + mute_w && my >= tb_y && my <= tb_y + tb_h);
                const Vec4 bg = muted
                    ? renderer::ui_tint(hov ? col_card_hi : col_card, col_danger, hov ? 0.34f : 0.24f)
                    : (hov ? col_card_hi : col_card);
                const Vec4 bdr = muted ? col_danger : (hov ? col_accent : col_border_hi);
                const Vec4 fg  = col_text;
                ui.rect_rounded(mute_x, tb_y, mute_w, tb_h, 7.0f * sc, bg, bdr, 1.0f * sc);

                // Crisp vector speaker icon (body + flare + waves or red X slash)
                const f32 ix = mute_x + 16.0f * sc;
                const f32 iy = tb_y + tb_h * 0.5f;
                const Vec4 ic_col = muted ? col_danger : col_accent;
                ui.rect(ix - 6.0f * sc, iy - 2.6f * sc, 3.6f * sc, 5.2f * sc, ic_col);
                ui.line(ix - 2.4f * sc, iy - 2.4f * sc, ix + 1.8f * sc, iy - 5.4f * sc, 1.8f * sc, ic_col);
                ui.line(ix - 2.4f * sc, iy + 2.4f * sc, ix + 1.8f * sc, iy + 5.4f * sc, 1.8f * sc, ic_col);
                ui.line(ix + 1.8f * sc, iy - 5.4f * sc, ix + 1.8f * sc, iy + 5.4f * sc, 1.8f * sc, ic_col);
                if (muted) {
                    ui.line(ix + 4.4f * sc, iy - 3.6f * sc, ix + 10.2f * sc, iy + 3.6f * sc, 1.9f * sc, col_danger);
                    ui.line(ix + 10.2f * sc, iy - 3.6f * sc, ix + 4.4f * sc, iy + 3.6f * sc, 1.9f * sc, col_danger);
                } else {
                    ui.line(ix + 4.8f * sc, iy - 2.8f * sc, ix + 6.2f * sc, iy, 1.6f * sc, ic_col);
                    ui.line(ix + 6.2f * sc, iy, ix + 4.8f * sc, iy + 2.8f * sc, 1.6f * sc, ic_col);
                    ui.line(ix + 7.6f * sc, iy - 4.8f * sc, ix + 9.4f * sc, iy, 1.5f * sc, ic_col);
                    ui.line(ix + 9.4f * sc, iy, ix + 7.6f * sc, iy + 4.8f * sc, 1.5f * sc, ic_col);
                }

                ui.text(mute_x + 31.0f * sc, tb_y + (tb_h - 12.5f * sc) * 0.5f,
                        muted ? "Muted" : "Sound", 12.5f * sc, fg);
                if (hov && ui_lmb_press) {
                    sfx_enabled_ = !sfx_enabled_;
                    audio_world_.set_master_gain(sfx_enabled_ ? sfx_master_vol_ : 0.0f);
                    toast(sfx_enabled_ ? "Sound: ON" : "Sound: MUTED");
                }
            }

            // Interactive Live Tutorials Launcher Button ([? Learn] — Shift+F1)
            const f32 learn_w = 82.0f * sc;
            const f32 learn_x = mute_x - learn_w - 8.0f * sc;
            if (learn_x > bx_t + 8.0f * sc) {
                tutorial_.register_anchor("toolbar.learn", {learn_x, tb_y, learn_w, tb_h});
                const bool l_on = tutorial_.is_active() || tutorial_.is_launcher_open();
                const bool hov = (mx >= learn_x && mx <= learn_x + learn_w && my >= tb_y && my <= tb_y + tb_h);
                const Vec4 lbg = l_on
                    ? renderer::ui_tint(hov ? col_card_hi : col_card, col_accent, hov ? 0.36f : 0.26f)
                    : (hov ? col_card_hi : col_card);
                const Vec4 lbd = l_on ? col_accent : (hov ? col_accent : col_border_hi);
                ui.rect_rounded(learn_x, tb_y, learn_w, tb_h, 7.0f * sc, lbg, lbd, 1.0f * sc);
                ui.circle_filled(learn_x + 15.0f * sc, tb_y + tb_h * 0.5f, 6.5f * sc,
                                 l_on ? col_accent : renderer::ui_alpha(col_accent, 0.24f), 14);
                ui.text(learn_x + 12.2f * sc, tb_y + (tb_h - 11.0f * sc) * 0.5f, "?", 11.0f * sc,
                        l_on ? col_ink : col_accent);
                ui.text(learn_x + 27.0f * sc, tb_y + (tb_h - 12.5f * sc) * 0.5f, "Learn", 12.5f * sc, col_text);
                if (hov && ui_lmb_press) {
                    if (tutorial_.is_launcher_open()) {
                        tutorial_.close_launcher();
                    } else {
                        tutorial_.open_launcher(std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "tutorials");
                        tutorial_courses_loaded_ = true;
                    }
                }
            }

            const usize n_tasks = active_task_count();
            if (n_tasks > 0) {
                const std::string tlbl = std::format("Tasks ({})", n_tasks);
                const f32 tw = ui.measure_text(tlbl, 12.0f * sc) + 22.0f * sc;
                const f32 tx_b = learn_x - tw - 8.0f * sc;
                if (tx_b > bx_t + 8.0f * sc) {
                    const bool hov = (mx >= tx_b && mx <= tx_b + tw && my >= tb_y && my <= tb_y + tb_h);
                    ui.rect_rounded(tx_b, tb_y, tw, tb_h, 7.0f * sc, col_selected, col_accent, 1.0f * sc);
                    ui.text(tx_b + 11.0f * sc, tb_y + (tb_h - 12.0f * sc) * 0.5f, tlbl, 12.0f * sc, col_text);
                    if (hov && ui_lmb_press) { left_panel_open = true; left_tab = LeftTab::Tasks; }
                }
            }
        }

        // Block underlying docked panel clicks while dropdown / modal / context menu / floating window / splitter is active OR while Game has mouse focus!
        panel_input_blocked = (!editor_mode && play_mouse_captured) ||
                              (active_dock_splitter != 0) || hov_split_l || hov_split_r || hov_split_b || hov_split_bl || hov_split_br ||
                              hov_split_center || hov_split_dual || hov_split_quad_v || hov_split_quad_h || hov_split_quad_c ||
                              pointer_over_floating_window(mx, my, sc) || show_tab_plus_menu_ || show_tools_overflow_menu_ ||
                              (open_top_menu_ >= 0) || (open_vp_menu_ >= 0) || (open_snap_menu_ >= 0) || show_play_menu_ || show_ctx_menu_ || show_shortcuts_modal_ || show_about_modal_ ||
                              show_file_menu_ || show_exit_dialog_ || cb_ctx_menu_open_ || show_add_menu_;

        // Shared NOVA Studio 1.0 Immediate-Mode UI Context (uses kNovaStudioTheme!)
        renderer::UiCtx uictx{ui, sc, W, H, mx, my, lmb_down, lmb_press, input.wheel_delta(),
                              panel_input_blocked, active_slider_id_};
        uictx.lmb_release = lmb_rel;
        uictx.float_top = top_h + gap; // floating windows stay below the title + toolbar rows
        uictx.slider_edit = &slider_type_edit_;
        uictx.slider_inp = &input;
        uictx.slider_focus = &focused_text_id;
        uictx.slider_dbl = input.was_double_clicked(platform::MouseButton::Left);
        uictx.slider_rmb = input.was_pressed(platform::MouseButton::Right);
        // A button armed by a press whose release we never saw (button hidden meanwhile) must not fire later.
        if (!lmb_down && !uictx.lmb_release && (active_slider_id_ & 0x80000000u) != 0u) active_slider_id_ = 0;

        // Far-left vertical navigation rail removed (all tools remain in Top Menus & Inspector tabs) -> +82px wider 3D Viewport!

        // ============================================================ CHROME-STYLE WINDOW TAB BAR ("Viewport | Game | Docked Tool Tabs | + | Side-by-Side")
        if (!viewport_maximized) {
            chrome_tab_strip_rect_ = {vp_panel_x, vp_panel_y, vp_panel_w, vp_tab_h};
            const f32 vty = vp_panel_y + 4.0f * sc;
            const f32 vth = 26.0f * sc;
            f32 vtx = vp_panel_x + 8.0f * sc;
            ui.rect(vp_panel_x + 1.0f * sc, vp_panel_y + vp_tab_h - 1.0f * sc, vp_panel_w - 2.0f * sc, 1.0f * sc, col_border);

            // Visual Magnetic Drop-Zone Glow when dragging any Floating Window over the Chrome Tab Bar!
            if (magnetic_dock_win_id_ >= 0) {
                ui.rect_rounded(vp_panel_x + 3.0f * sc, vp_panel_y + 2.0f * sc, vp_panel_w - 6.0f * sc, vp_tab_h - 4.0f * sc,
                                6.0f * sc, renderer::ui_alpha(col_selected, 0.65f), col_accent, 1.5f * sc);
            }

            // Visual Center Side-by-Side Vertical Splitter Bar (glows cyan when hovered/dragged!)
            if (has_docked_tab && dock_split_mode_ && docked_pane_rect_.z > 40.0f) {
                const f32 div_x = active_vp_x1 + 1.5f * sc;
                ui.rect(div_x, vp_y0, 3.0f * sc, vp_y1 - vp_y0,
                        (hov_split_center || active_dock_splitter == 4) ? col_accent : col_border);
            }

            // Right-side controls reservation: [Isolate] + [Split] + [Expand]
            const f32 ex_x = vp_panel_x + vp_panel_w - 30.0f * sc;
            const f32 spl_btn_w = 64.0f * sc;
            const f32 spl_btn_x = ex_x - spl_btn_w - 6.0f * sc;
            const f32 iso_btn_w = (editor_mode && active_dock_tab_ >= 0) ? (68.0f * sc) : 0.0f;
            const f32 iso_btn_x = spl_btn_x - (iso_btn_w > 0.0f ? (iso_btn_w + 5.0f * sc) : 0.0f);
            const f32 tabs_max_x = (iso_btn_w > 0.0f ? iso_btn_x : spl_btn_x) - 32.0f * sc;

            // 1. [Viewport] Permanent Chrome Tab
            const f32 vtw = 98.0f * sc;
            const bool vp_active = editor_mode && (active_dock_tab_ < 0 || dock_split_mode_);
            const bool hov_vp = !panel_input_blocked && (mx >= vtx && mx <= vtx + vtw && my >= vty && my <= vty + vth);
            if (vp_active) {
                ui.rect_rounded(vtx, vty, vtw, vth, 7.0f * sc, col_selected, col_border_hi, 1.0f * sc);
                ui.rect(vtx + 8.0f * sc, vty, vtw - 16.0f * sc, 2.0f * sc, col_accent);
            } else if (hov_vp) {
                ui.rect_rounded(vtx, vty, vtw, vth, 7.0f * sc, col_card);
            }
            ui.icon(renderer::UiIcon::Cube, vtx + 14.0f * sc, vty + vth * 0.5f, 13.0f * sc, vp_active ? col_accent : col_muted);
            ui.text(vtx + 25.0f * sc, uictx.text_y(vty, vth, 12.5f * sc), "Viewport", 12.5f * sc, vp_active ? col_text : (hov_vp ? col_text : col_muted));
            if (hov_vp && ui_lmb_press) {
                if (!editor_mode) stop_play_mode(world);
                else if (active_dock_tab_ >= 0) {
                    if (dock_tab_isolated_) exit_dock_tab_isolate(true);
                    active_dock_tab_ = -1;
                }
            }
            vtx += vtw + 4.0f * sc;

            // 2. [Game] Permanent Tab
            const f32 gtw = 62.0f * sc;
            const bool hov_game = !panel_input_blocked && (mx >= vtx && mx <= vtx + gtw && my >= vty && my <= vty + vth);
            if (!editor_mode) {
                ui.rect_rounded(vtx, vty, gtw, vth, 7.0f * sc, renderer::ui_tint(col_card, col_green, 0.28f), col_green, 1.0f * sc);
            } else if (hov_game) {
                ui.rect_rounded(vtx, vty, gtw, vth, 7.0f * sc, col_card);
            }
            ui.text(vtx + 12.0f * sc, uictx.text_y(vty, vth, 12.5f * sc), "Game", 12.5f * sc,
                    !editor_mode ? col_green : (hov_game ? col_text : col_muted));
            if (editor_mode && hov_game && ui_lmb_press) { exit_mesh_edit_mode(); enter_play_mode(); }
            vtx += gtw + 6.0f * sc;

            if (!editor_mode) {
                if (has_docked_tab && dock_split_mode_) {
                    const std::string tlbl = chrome_tab_label(active_dock_tab_);
                    const Vec4 tacc = chrome_tab_accent(active_dock_tab_);
                    const f32 tw = std::min(168.0f * sc, std::max(92.0f * sc, ui.measure_text(tlbl, 11.6f * sc) + 34.0f * sc));
                    if (vtx + tw + 8.0f * sc < spl_btn_x) {
                        ui.rect_rounded(vtx, vty, tw, vth, 7.0f * sc, col_selected, renderer::ui_alpha(tacc, 0.85f), 1.0f * sc);
                        ui.rect(vtx + 8.0f * sc, vty, tw - 16.0f * sc, 2.2f * sc, tacc);
                        ui.icon(chrome_tab_icon(active_dock_tab_), vtx + 12.0f * sc, vty + vth * 0.5f, 12.0f * sc, tacc);
                        ui.text(vtx + 22.0f * sc, uictx.text_y(vty, vth, 11.6f * sc),
                                renderer::ui_fit_label(ui, tlbl, 11.6f * sc, tw - 28.0f * sc),
                                11.6f * sc, col_text);
                        vtx += tw + 8.0f * sc;
                    }
                }
                const f32 hint_max_w = std::max(0.0f, spl_btn_x - vtx - 10.0f * sc);
                if (hint_max_w > 48.0f * sc) {
                    const std::string pie_hint = play_mouse_captured
                        ? "GAME FOCUS  |  ESC: Free Mouse for UI  |  F5: Stop"
                        : "MOUSE FREE (UI Active)  |  Click Game View to Resume  |  ESC / Stop";
                    ui.text(vtx, uictx.text_y(vty, vth, 11.2f * sc),
                            renderer::ui_fit_label(ui, pie_hint, 11.2f * sc, hint_max_w), 11.2f * sc,
                            play_mouse_captured ? col_green : col_amber);
                }

                // Keep [Split] toggle accessible in PIE so the user can show/hide the side-by-side tool (e.g. Blueprint Editor) live!
                if (active_dock_tab_ >= 0) {
                    const bool hov_spl = !panel_input_blocked && (mx >= spl_btn_x && mx <= spl_btn_x + spl_btn_w && my >= vty && my <= vty + vth);
                    const bool spl_on = dock_split_mode_;
                    ui.rect_rounded(spl_btn_x, vty, spl_btn_w, vth, 6.0f * sc,
                                    spl_on ? col_selected : (hov_spl ? col_card_hi : col_card),
                                    spl_on ? col_accent : col_border, 1.0f * sc);
                    {
                        const f32 ix = spl_btn_x + 7.0f * sc, iy = vty + 7.0f * sc, iw = 12.0f * sc, ih = 12.0f * sc;
                        const Vec4 icc = spl_on ? col_accent : (hov_spl ? col_text : col_muted);
                        ui.rect_outline(ix, iy, iw, ih, 1.15f * sc, icc);
                        ui.line(ix + iw * 0.5f, iy, ix + iw * 0.5f, iy + ih, 1.15f * sc, icc);
                    }
                    ui.text(spl_btn_x + 23.0f * sc, uictx.text_y(vty, vth, 11.2f * sc), "Split", 11.2f * sc,
                            spl_on ? col_accent : (hov_spl ? col_text : col_muted));
                    if (hov_spl) uictx.set_tooltip("Toggle Side-by-Side Split View during Play (Game View + Active Tab)");
                    if (hov_spl && ui_lmb_press) {
                        dock_split_mode_ = !dock_split_mode_;
                        toast(dock_split_mode_ ? "Play Split View: ON (Game + Active Tab)" : "Play Split View: OFF");
                    }
                }
            } else {
                // 3. Open Chrome Tool Tabs (Reorder horizontally by drag | Drag downward to tear off as Floating | Middle-Click / [x] to Close!)
                if (!lmb_down) dragging_chrome_tab_ = -1;
                const bool mmb_press = input.was_pressed(platform::MouseButton::Middle);
                int tab_to_close = -1;
                int tab_to_tear = -1;
                int swap_a = -1, swap_b = -1;

                // Subtle vertical divider between Viewport/Game and Tool Tabs
                ui.rect(vtx, vty + 4.0f * sc, 1.0f * sc, vth - 8.0f * sc, col_border);
                vtx += 6.0f * sc;

                std::vector<int> open_tabs;
                for (int tid : chrome_tab_order_) {
                    if (const auto* tw = floating_window_by_id(tid); tw && tw->open && tw->docked) {
                        open_tabs.push_back(tid);
                    }
                }
                const f32 avail_w = std::max(80.0f * sc, tabs_max_x - vtx);
                const f32 max_each = open_tabs.empty() ? 150.0f * sc : std::clamp((avail_w - static_cast<f32>(open_tabs.size()) * 4.0f * sc) / static_cast<f32>(open_tabs.size()), 96.0f * sc, 174.0f * sc);

                for (usize ti = 0; ti < open_tabs.size(); ++ti) {
                    const int tid = open_tabs[ti];
                    const std::string tlbl = chrome_tab_label(tid);
                    const Vec4 tacc = chrome_tab_accent(tid);
                    const f32 tw = std::min(max_each, std::max(96.0f * sc, ui.measure_text(tlbl, 11.8f * sc) + 46.0f * sc));
                    if (vtx + tw > tabs_max_x) break;

                    const bool is_act = (active_dock_tab_ == tid);
                    const f32 close_sz = 16.0f * sc;
                    const f32 close_x = vtx + tw - close_sz - 4.0f * sc;
                    const f32 close_y = vty + (vth - close_sz) * 0.5f;
                    const bool hov_tab = !panel_input_blocked && (mx >= vtx && mx <= vtx + tw && my >= vty && my <= vty + vth);
                    const bool hov_cls = hov_tab && (mx >= close_x && mx <= close_x + close_sz && my >= close_y && my <= close_y + close_sz);

                    ui.rect_rounded(vtx, vty, tw, vth, 7.0f * sc,
                    is_act ? col_selected : (hov_tab ? col_card_hi : col_card),
                                    is_act ? renderer::ui_alpha(tacc, 0.85f) : col_border, 1.0f * sc);
                    if (is_act) {
                        ui.rect(vtx + 8.0f * sc, vty, tw - 16.0f * sc, 2.2f * sc, tacc);
                    }
                    ui.icon(chrome_tab_icon(tid), vtx + 12.0f * sc, vty + vth * 0.5f, 12.0f * sc, is_act ? tacc : col_muted);
                    ui.text(vtx + 22.0f * sc, uictx.text_y(vty, vth, 11.6f * sc),
                            renderer::ui_fit_label(ui, tlbl, 11.6f * sc, tw - 44.0f * sc),
                            11.6f * sc, is_act ? col_text : (hov_tab ? col_text : col_muted));
                    if (hov_cls) {
                        ui.rect_rounded(close_x, close_y, close_sz, close_sz, 4.0f * sc, renderer::ui_alpha(col_danger, 0.90f));
                    }
                    ui.icon(renderer::UiIcon::Close, close_x + close_sz * 0.5f, close_y + close_sz * 0.5f, 8.5f * sc,
                            hov_cls ? col_ink : (hov_tab || is_act ? col_muted : col_disabled));

                    if (hov_tab) {
                        uictx.set_tooltip(tlbl + "  |  Drag horizontally to reorder  |  Drag down to pop out  |  Middle-Click to close");
                        if (hov_cls && ui_lmb_press) {
                            tab_to_close = tid;
                        } else if (mmb_press) {
                            tab_to_close = tid;
                        } else if (ui_lmb_press) {
                            active_dock_tab_ = tid;
                            dragging_chrome_tab_ = tid;
                            dragging_chrome_tab_start_ = {mx, my};
                        }
                    }
                    // Drag-to-Reorder horizontally like Chrome!
                    if (dragging_chrome_tab_ >= 0 && dragging_chrome_tab_ != tid && hov_tab && lmb_down) {
                        swap_a = dragging_chrome_tab_;
                        swap_b = tid;
                    }
                    vtx += tw + 4.0f * sc;
                }

                // Tear-off downward gesture: dragging a Chrome tab below the bar detaches it smoothly into a Floating Window!
                if (dragging_chrome_tab_ >= 0 && lmb_down && (my - dragging_chrome_tab_start_.y) > 26.0f * sc) {
                    tab_to_tear = dragging_chrome_tab_;
                    dragging_chrome_tab_ = -1;
                }
                if (swap_a >= 0 && swap_b >= 0) {
                    auto ia = std::find(chrome_tab_order_.begin(), chrome_tab_order_.end(), swap_a);
                    auto ib = std::find(chrome_tab_order_.begin(), chrome_tab_order_.end(), swap_b);
                    if (ia != chrome_tab_order_.end() && ib != chrome_tab_order_.end()) std::iter_swap(ia, ib);
                }
                if (tab_to_close >= 0) close_dock_tab(tab_to_close);
                if (tab_to_tear >= 0) {
                    undock_window_to_float(tab_to_tear, mx - 180.0f * sc, my - 14.0f * sc, true);
                    toast("Detached Floating Window: " + chrome_tab_label(tab_to_tear));
                }

                // 4. Chrome [+] Quick New Tab Button (opens dropdown to dock/open any Studio tool!)
                const f32 np_sz = 24.0f * sc;
                const bool hov_np = !panel_input_blocked && (mx >= vtx && mx <= vtx + np_sz && my >= vty + 1.0f * sc && my <= vty + vth - 1.0f * sc);
                if (hov_np || show_tab_plus_menu_) {
                    ui.rect_rounded(vtx, vty + 1.0f * sc, np_sz, vth - 2.0f * sc, 6.0f * sc, show_tab_plus_menu_ ? col_selected : col_card);
                }
                ui.icon(renderer::UiIcon::Plus, vtx + np_sz * 0.5f, vty + vth * 0.5f, 11.5f * sc, hov_np || show_tab_plus_menu_ ? col_accent : col_muted);
                if (hov_np) uictx.set_tooltip("Open Tool Window Tab (Ctrl+Tab to switch | Ctrl+1..5)");
                tab_plus_opened_this_frame_ = false;
                if (hov_np && ui_lmb_press) {
                    show_tab_plus_menu_ = !show_tab_plus_menu_;
                    tab_plus_opened_this_frame_ = show_tab_plus_menu_;
                    tab_plus_pos_ = {vtx, vp_panel_y + vp_tab_h + 2.0f * sc};
                }

                // 4.5 Right-Aligned [Isolate] Active Tab Button (Fullscreen Blueprint / Tool Tab without Viewport & sidebars!)
                if (iso_btn_w > 0.0f) {
                    const bool hov_iso = !panel_input_blocked && (mx >= iso_btn_x && mx <= iso_btn_x + iso_btn_w && my >= vty && my <= vty + vth);
                    const Vec4 iso_bg = dock_tab_isolated_
                        ? renderer::ui_tint(col_card, col_green, hov_iso ? 0.38f : 0.28f)
                        : (hov_iso ? col_card_hi : col_card);
                    const Vec4 iso_bd = dock_tab_isolated_ ? col_green : col_border;
                    ui.rect_rounded(iso_btn_x, vty, iso_btn_w, vth, 6.0f * sc, iso_bg, iso_bd, 1.0f * sc);
                    const char* iso_lbl = dock_tab_isolated_ ? "Restore" : "Isolate";
                    const f32 ilw = ui.measure_text(iso_lbl, 11.2f * sc);
                    ui.text(iso_btn_x + (iso_btn_w - ilw) * 0.5f, uictx.text_y(vty, vth, 11.2f * sc), iso_lbl, 11.2f * sc,
                            dock_tab_isolated_ ? col_green : (hov_iso ? col_text : col_muted));
                    if (hov_iso) uictx.set_tooltip(dock_tab_isolated_
                                                       ? "Restore Studio Panels & Split Layout"
                                                       : "Isolate Active Tab Fullscreen (Hide Viewport & Sidebars)");
                    if (hov_iso && ui_lmb_press) {
                        toggle_dock_tab_isolate();
                    }
                }

                // 5. Right-Aligned [Split] Side-by-Side Toggle Button (Viewport Left + Active Tab Right!)
                const bool hov_spl = !panel_input_blocked && (mx >= spl_btn_x && mx <= spl_btn_x + spl_btn_w && my >= vty && my <= vty + vth);
                const bool spl_on = dock_split_mode_ && (active_dock_tab_ >= 0);
                ui.rect_rounded(spl_btn_x, vty, spl_btn_w, vth, 6.0f * sc,
                                spl_on ? col_selected : (hov_spl ? col_card_hi : col_card),
                                spl_on ? col_accent : col_border, 1.0f * sc);
                // Side-by-side split icon
                {
                    const f32 ix = spl_btn_x + 7.0f * sc, iy = vty + 7.0f * sc, iw = 12.0f * sc, ih = 12.0f * sc;
                    const Vec4 icc = spl_on ? col_accent : (hov_spl ? col_text : col_muted);
                    ui.rect_outline(ix, iy, iw, ih, 1.15f * sc, icc);
                    ui.line(ix + iw * 0.5f, iy, ix + iw * 0.5f, iy + ih, 1.15f * sc, icc);
                }
                ui.text(spl_btn_x + 23.0f * sc, uictx.text_y(vty, vth, 11.2f * sc), "Split", 11.2f * sc,
                        spl_on ? col_accent : (hov_spl ? col_text : col_muted));
                if (hov_spl) uictx.set_tooltip("Toggle Side-by-Side Split View (3D Viewport + Active Tab)");
                if (hov_spl && ui_lmb_press) {
                    if (dock_tab_isolated_) {
                        exit_dock_tab_isolate(false);
                        dock_split_mode_ = true;
                    } else {
                        dock_split_mode_ = !dock_split_mode_;
                    }
                    toast(dock_split_mode_ ? "Side-by-Side Split: ON (Viewport + Active Tab)" : "Full Chrome Tab Mode (Click Viewport tab or Ctrl+Tab to switch)");
                }
            }

            // Right-side Viewport Maximize/Restore (or Isolate Active Tab when in Full Tab mode!)
            const bool hov_ex = !panel_input_blocked && (mx >= ex_x && mx <= ex_x + 22.0f * sc && my >= vty && my <= vty + vth);
            const bool full_tab_focus = editor_mode && (active_dock_tab_ >= 0) && !dock_split_mode_;
            if (hov_ex) {
                ui.rect_rounded(ex_x, vty, 22.0f * sc, vth, 6.0f * sc, col_card);
                uictx.set_tooltip(!editor_mode ? "Switch to Fullscreen Play"
                                               : (full_tab_focus
                                                      ? (dock_tab_isolated_ ? "Restore Studio Panels" : "Isolate Active Tab Fullscreen")
                                                      : "Maximize 3D Viewport"));
            }
            ui.icon(renderer::UiIcon::Expand, ex_x + 11.0f * sc, vty + vth * 0.5f, 12.0f * sc,
                    (dock_tab_isolated_ && full_tab_focus) ? col_green : (hov_ex ? col_text : col_muted));
            if (hov_ex && ui_lmb_press) {
                if (!editor_mode) {
                    play_fullscreen = true;
                    play_mouse_captured = true;
                    toast("Switched to Play Fullscreen (ESC to stop)");
                } else if (full_tab_focus) {
                    toggle_dock_tab_isolate();
                } else {
                    viewport_maximized = !viewport_maximized;
                }
            }
        }

        // ============================================================ FROSTED VIEWPORT SUB-BAR (View v | Filter v | Camera v | Capture v)
        bool vp_menu_hit = false;
        const bool vp_hud_visible = editor_mode && (viewport_maximized || active_dock_tab_ < 0 || dock_split_mode_);
        if (vp_hud_visible) {
            const f32 hud_h = 28.0f * sc;
            const f32 hud_y = vp_y0 + 8.0f * sc;
            vp_menu_y_ = hud_y + hud_h + 4.0f * sc;
            const Vec4 pill_bg = renderer::ui_alpha(col_card, 0.80f);
            const Vec4 pill_hov = renderer::ui_alpha(col_card_hi, 0.92f);
            const Vec4 pill_bd = renderer::ui_alpha(col_border_hi, 0.45f);

            f32 vx = vp_x0 + 8.0f * sc;
            if (viewport_maximized) {
                if (uictx.button_at(vx, hud_y, 74.0f * sc, hud_h, "Restore", true, col_accent, 11.5f, "Restore Studio Dock Panels")) {
                    viewport_maximized = false;
                }
                vx += 80.0f * sc;
            }

            // 4 Clean FrostEd Dropdown Menus: View | Filter | Camera | Capture (with Hover-Scrub!)
            const char* left_mode_short =
                (left_vp_shading_mode == 1u) ? "Lit+W" :
                (left_vp_shading_mode == 2u) ? "Wire" :
                (left_vp_shading_mode == 3u) ? "Clay" :
                (left_vp_shading_mode == 4u) ? "LookDev" : rt_view_short;
            const std::array<std::string, 4> kVpMenus = {
                std::format("View: {}", left_mode_short),
                "Filter",
                camera_rig.pilot_camera
                    ? std::format("Cam {:.0f}mm", camera_rig.focal_length_mm)
                    : "Camera",
                "Capture",
            };
            for (int vi = 0; vi < 4; ++vi) {
                const f32 fs = 12.0f * sc;
                const f32 pw = ui.measure_text(kVpMenus[static_cast<usize>(vi)], fs) + 30.0f * sc;
                const bool act = (open_vp_menu_ == vi);
                const bool hov = !show_exit_dialog_ && !show_shortcuts_modal_ && !show_about_modal_ &&
                                 (open_top_menu_ < 0) && !show_play_menu_ && !show_ctx_menu_ && !show_file_menu_ && !show_add_menu_ && !cb_ctx_menu_open_ &&
                                 (mx >= vx && mx <= vx + pw && my >= hud_y && my <= hud_y + hud_h);
                ui.rect_rounded(vx, hud_y, pw, hud_h, 7.0f * sc, act ? col_selected : (hov ? pill_hov : pill_bg),
                                act ? col_accent : pill_bd, 1.0f * sc);
                ui.text(vx + 10.0f * sc, hud_y + (hud_h - fs) * 0.5f, kVpMenus[static_cast<usize>(vi)], fs, col_text);
                ui.icon(renderer::UiIcon::ChevronDown, vx + pw - 11.0f * sc, hud_y + hud_h * 0.5f, 10.0f * sc, col_muted);
                vp_menu_x_[static_cast<usize>(vi)] = vx;
                if (hov && open_vp_menu_ >= 0 && open_vp_menu_ != vi) {
                    open_vp_menu_ = vi;
                }
                if (hov && ui_lmb_press) {
                    open_vp_menu_ = (open_vp_menu_ == vi) ? -1 : vi;
                    open_top_menu_ = -1;
                    vp_menu_hit = true;
                }
                vx += pw + 6.0f * sc;
            }

            // Contextual Active Status Pills + Blender Quick View & Dual 3D Viewport Bar!
            {
                const bool dual_on = (viewport_layout == ViewportLayout::DualCam);
                const f32 dw_b = 72.0f * sc;
                tutorial_.register_anchor("viewport.dual3d", {vx, hud_y, dw_b, hud_h});
                if (uictx.button_at(vx, hud_y, dw_b, hud_h, dual_on ? "Dual 3D" : "Dual 3D",
                                    dual_on, col_accent, 11.2f,
                                    "Toggle Dual 3D Viewport (Left = Work View | Right = Live Camera Preview / 2nd 3D View)")) {
                    if (dual_on) {
                        viewport_layout = ViewportLayout::Single;
                        toast("Single Full 3D Viewport (1x)");
                    } else {
                        viewport_layout = ViewportLayout::DualCam;
                        // Ensure at least one CineCamera exists for live preview!
                        bool any_cam = false;
                        for (usize ei = 0; ei < entities.size(); ++ei) {
                            if (entities[ei].kind == EntityKind::CineCamera) {
                                any_cam = true;
                                if (preview_camera_entity < 0) preview_camera_entity = static_cast<int>(ei);
                                break;
                            }
                        }
                        if (!any_cam) {
                            const Vec3 fc = math::normalize(cam.target - cam.position);
                            const f32 yd = math::degrees(std::atan2(-fc.x, -fc.z));
                            const f32 pd = math::degrees(std::asin(std::clamp(fc.y, -0.98f, 0.98f)));
                            preview_camera_entity = spawn_cine_camera(world, cam.position, {pd, yd, 0.0f});
                        }
                        toast("Dual 3D Viewport ON — Left: Work View | Right: Live Camera Preview");
                    }
                }
                vx += dw_b + 5.0f * sc;

                const f32 addc_w = 56.0f * sc;
                if (uictx.button_at(vx, hud_y, addc_w, hud_h, "+ Cam", false, theme.domain_camera, 11.2f,
                                    "Add a new Camera at current view & open Live Camera Preview")) {
                    const Vec3 fc = math::normalize(cam.target - cam.position);
                    const f32 yd = math::degrees(std::atan2(-fc.x, -fc.z));
                    const f32 pd = math::degrees(std::asin(std::clamp(fc.y, -0.98f, 0.98f)));
                    const int ci = spawn_cine_camera(world, cam.position, {pd, yd, 0.0f});
                    preview_camera_entity = ci;
                    second_vp_mode = 0u;
                    viewport_layout = ViewportLayout::DualCam;
                    toast(std::format("Added '{}' -> Live Preview Viewport Active!", entities[static_cast<usize>(ci)].name));
                }
                vx += addc_w + 6.0f * sc;

                // Clean single "Views" dropdown pill (replaces 5 cramped truncated 1/3/7/5/0 buttons; hotkeys still work!)
                const bool cam_active_v = (piloted_camera_entity >= 0 || camera_rig.pilot_camera);
                const std::string view_pill_lbl = cam_active_v
                    ? "Camera"
                    : (!view_axis_label.empty() && view_axis_label != "Persp"
                           ? view_axis_label
                           : (ortho_view_active ? "Ortho" : "Persp"));
                const f32 vpw = std::max(76.0f * sc, ui.measure_text(view_pill_lbl, 11.4f * sc) + 28.0f * sc);
                if (vx + vpw < active_vp_x1 - 92.0f * sc) {
                    vp_menu_x_[4] = vx;
                    const bool act_v = (open_vp_menu_ == 4) || ortho_view_active || cam_active_v;
                    const bool hov_v = !panel_input_blocked && (mx >= vx && mx <= vx + vpw && my >= hud_y && my <= hud_y + hud_h);
                    ui.rect_rounded(vx, hud_y, vpw, hud_h, 7.0f * sc,
                                    act_v ? col_selected : (hov_v ? pill_hov : pill_bg),
                                    act_v ? (ortho_view_active ? col_amber : col_accent) : col_border_hi, 1.0f * sc);
                    const f32 vfs = 11.4f * sc;
                    ui.text(vx + 10.0f * sc, hud_y + (hud_h - vfs) * 0.5f, view_pill_lbl, vfs,
                            ortho_view_active ? col_amber : col_text);
                    ui.icon(renderer::UiIcon::ChevronDown, vx + vpw - 11.0f * sc, hud_y + hud_h * 0.5f, 10.0f * sc, col_muted);
                    if (hov_v) {
                        uictx.set_tooltip("Viewport Projection & Camera Angles [1 Front | 3 Right | 7 Top | 5 Persp/Ortho | 0 Cam | Alt+MMB Flick]");
                    }
                    if (hov_v && ui_lmb_press) {
                        open_vp_menu_ = (open_vp_menu_ == 4) ? -1 : 4;
                        open_top_menu_ = -1;
                        vp_menu_hit = true;
                    }
                    vx += vpw + 6.0f * sc;
                }
            }
            if (camera_rig.pilot_camera || piloted_camera_entity >= 0) {
                if (uictx.button_kind(vx, hud_y, 96.0f * sc, hud_h, "X Exit Cam", renderer::UiButtonKind::Danger, false,
                                      col_danger, 11.0f, "Exit Camera View [0 / ESC]")) {
                    toggle_cam_view_req = true;
                }
                vx += 102.0f * sc;
            }
            if (camera_rig.focus_pick_mode) {
                if (uictx.button_at(vx, hud_y, 108.0f * sc, hud_h, "Focus Wand ON", true, col_amber, 11.0f,
                                    "Click anywhere in 3D to rack-focus (click again to cancel)")) {
                    camera_rig.focus_pick_mode = false;
                }
                vx += 114.0f * sc;
            }
            if (stream_rec_active) {
                const int r_sec = static_cast<int>(stream_rec_elapsed);
                const std::string rec_lbl = std::format("REC {:02d}:{:02d}", r_sec / 60, r_sec % 60);
                if (uictx.button_kind(vx, hud_y, 88.0f * sc, hud_h, rec_lbl, renderer::UiButtonKind::Danger, false,
                                      col_danger, 11.0f, "Click or press F4 to stop MP4 recording")) {
                    stream_rec_toggle_req = true;
                }
            }

            // A2.5 Optional Left Viewport LookDev Studio Overlay (Slot 6 when Left Pane is set to LookDev!)
            dual_shading_menu_hit_ = false;
            if (left_vp_shading_mode == 4u && main_viewport_rect.z > 64.0f && main_viewport_rect.w > 64.0f) {
                const rhi::TextureHandle ldev_tex = world.studio_preview_texture(6u);
                if (ldev_tex.valid()) {
                    ui.textured_rect(main_viewport_rect.x, main_viewport_rect.y,
                                     main_viewport_rect.z, main_viewport_rect.w, ldev_tex);
                }
            }

            // A3. Live Dual 3D Viewport (Work View + Live Camera Preview / 2nd 3D View) OR CAD Ortho Panes (Split2 / Quad4)!
            if (viewport_layout == ViewportLayout::DualCam && second_viewport_rect.z > 64.0f && second_viewport_rect.w > 64.0f) {
                static constexpr const char* kShadeLbls[5] = {"Lit", "Lit+W", "Wire", "Clay", "LookDev"};
                const Vec4 kShadeCols[5] = {
                    col_accent,
                    col_green,
                    col_amber,
                    Vec4{0.86f, 0.78f, 0.64f, 1.0f},
                    theme.domain_camera,
                };
                // Crisp border around Left Work Viewport + subtle badge + independent Left Shading Mode selector!
                ui.rect_outline(main_viewport_rect.x, main_viewport_rect.y, main_viewport_rect.z, main_viewport_rect.w,
                                1.5f * sc, renderer::ui_alpha(col_accent, 0.72f));
                const std::string work_lbl = std::format("WORK  |  {}", view_axis_label);
                const f32 work_bw = std::max(96.0f * sc, ui.measure_text(work_lbl, 10.5f * sc) + 18.0f * sc);
                const f32 lby = main_viewport_rect.y + 6.0f * sc;
                const f32 lbh = 21.0f * sc;
                ui.rect_rounded(main_viewport_rect.x + 8.0f * sc, lby, work_bw, lbh,
                                5.0f * sc, {0.05f, 0.07f, 0.11f, 0.84f}, renderer::ui_alpha(col_accent, 0.45f), 1.0f);
                ui.text(main_viewport_rect.x + 15.0f * sc, lby + (lbh - 10.5f * sc) * 0.5f,
                        work_lbl, 10.5f * sc, col_text);
                {
                    const u8 lm = left_vp_shading_mode % 5u;
                    const char* slbl = kShadeLbls[lm];
                    const f32 lsx = main_viewport_rect.x + 8.0f * sc + work_bw + 5.0f * sc;
                    const f32 lsw = std::max(54.0f * sc, ui.measure_text(slbl, 10.0f * sc) + 26.0f * sc);
                    const bool act_lm = (dual_shading_menu_pane_ == 0);
                    const bool hov_lm = !panel_input_blocked && (mx >= lsx && mx <= lsx + lsw && my >= lby && my <= lby + lbh);
                    ui.rect_rounded(lsx, lby, lsw, lbh, 5.0f * sc,
                                    act_lm ? col_selected : (hov_lm ? col_card_hi : Vec4{0.05f, 0.07f, 0.11f, 0.86f}),
                                    renderer::ui_alpha(kShadeCols[lm], act_lm || hov_lm ? 0.95f : 0.62f), 1.0f * sc);
                    ui.text(lsx + 8.0f * sc, lby + (lbh - 10.0f * sc) * 0.5f, slbl, 10.0f * sc,
                            (lm == 0u) ? col_text : kShadeCols[lm]);
                    ui.icon(renderer::UiIcon::ChevronDown, lsx + lsw - 9.0f * sc, lby + lbh * 0.5f, 9.0f * sc, col_muted);
                    if (hov_lm) {
                        uictx.set_tooltip("Left Viewport Render Mode (LMB: Choose Mode | RMB: Quick Cycle)");
                        if (ui_lmb_press) {
                            dual_shading_menu_pane_ = (dual_shading_menu_pane_ == 0) ? -1 : 0;
                            dual_shading_menu_x_ = lsx;
                            dual_shading_menu_y_ = lby + lbh + 4.0f * sc;
                            dual_shading_menu_hit_ = true;
                            open_vp_menu_ = -1;
                            open_top_menu_ = -1;
                        } else if (input.was_pressed(platform::MouseButton::Right)) {
                            set_left_shading_mode(static_cast<u8>((left_vp_shading_mode + 1u) % 5u));
                        }
                    }
                }

                // Draggable Center Vertical Divider
                const f32 div_x = main_viewport_rect.x + main_viewport_rect.z + 1.5f * sc;
                ui.rect(div_x, main_viewport_rect.y, 3.0f * sc, main_viewport_rect.w,
                        (active_dock_splitter == 5) ? col_accent : col_border_hi);

                // Right Live 3D PBR Viewport Panel
                const f32 px0 = second_viewport_rect.x;
                const f32 py0 = second_viewport_rect.y;
                const f32 pw  = second_viewport_rect.z;
                const f32 ph  = second_viewport_rect.w;
                const f32 hdr_h = 26.0f * sc;
                const bool hov_r = !panel_input_blocked && (mx >= px0 && mx <= px0 + pw && my >= py0 + hdr_h && my <= py0 + ph);

                ui.rect_rounded(px0, py0, pw, ph, 4.0f * sc, {0.036f, 0.042f, 0.056f, 0.98f},
                                hov_r ? theme.domain_camera : col_border_hi, 1.4f * sc);

                // Interactive Camera Navigation directly inside the Right 3D Viewport!
                if (hov_r) {
                    const bool alt_r = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);
                    const bool sh_r  = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
                    const bool mmb_r = input.is_down(platform::MouseButton::Middle);
                    const bool rmb_r = input.is_down(platform::MouseButton::Right);
                    const f32  whl_r = input.wheel_delta();
                    if (second_vp_mode == 0u && preview_camera_entity >= 0 &&
                        preview_camera_entity < static_cast<int>(entities.size()) &&
                        entities[static_cast<usize>(preview_camera_entity)].kind == EntityKind::CineCamera) {
                        // Live-steer the Preview CineCamera directly inside the Right Preview pane!
                        auto& ce = entities[static_cast<usize>(preview_camera_entity)];
                        const Vec3 cf = ce.forward_dir();
                        const Vec3 cr = ce.right_dir();
                        const Vec3 cu = ce.up_dir();
                        if (mmb_r && sh_r) {
                            ce.position += (-cr * input.mouse_dx() + cu * input.mouse_dy()) * 0.012f;
                        } else if (rmb_r || (mmb_r && !alt_r)) {
                            ce.rotation_deg.y -= input.mouse_dx() * 0.22f;
                            ce.rotation_deg.x = std::clamp(ce.rotation_deg.x - input.mouse_dy() * 0.22f, -85.0f, 85.0f);
                            ce.use_quat_rotation = false;
                        }
                        if (std::abs(whl_r) > 0.01f) {
                            ce.position += cf * (whl_r * 0.75f);
                        }
                    } else if (second_vp_mode == 1u) {
                        // Independent 2nd Free 3D Work View (MMB/RMB orbit, Shift+MMB pan, Wheel dolly!)
                        const Vec3 sf{std::cos(second_cam_pitch) * std::cos(second_cam_yaw), std::sin(second_cam_pitch),
                                      std::cos(second_cam_pitch) * std::sin(second_cam_yaw)};
                        const Vec3 sr = math::normalize(math::cross(sf, {0.0f, 1.0f, 0.0f}));
                        const Vec3 su = math::cross(sr, sf);
                        if (mmb_r && sh_r) {
                            second_cam_pos += (-sr * input.mouse_dx() + su * input.mouse_dy()) * 0.014f;
                        } else if (mmb_r || rmb_r) {
                            const Vec3 piv = (selected >= 0 && selected < static_cast<int>(entities.size()))
                                                 ? entities[static_cast<usize>(selected)].world_center()
                                                 : (second_cam_pos + sf * 5.0f);
                            const f32 dist = std::clamp(math::length(piv - second_cam_pos), 0.6f, 120.0f);
                            second_cam_yaw += input.mouse_dx() * 0.006f;
                            second_cam_pitch = std::clamp(second_cam_pitch - input.mouse_dy() * 0.006f, -1.45f, 1.45f);
                            const Vec3 nf{std::cos(second_cam_pitch) * std::cos(second_cam_yaw), std::sin(second_cam_pitch),
                                          std::cos(second_cam_pitch) * std::sin(second_cam_yaw)};
                            second_cam_pos = piv - nf * dist;
                        }
                        if (std::abs(whl_r) > 0.01f) {
                            second_cam_pos += sf * (whl_r * 0.95f);
                        }
                    }
                }

                // Draw Live Hardware GPU-Rendered 3D Texture: Full Real WorldRenderer OR Fast 3-Point LookDev!
                const rhi::TextureHandle prev_tex = (second_vp_shading_mode == 4u)
                                                        ? world.studio_preview_texture(5u)
                                                        : world.secondary_view_texture();
                if (prev_tex.valid()) {
                    ui.textured_rect(px0 + 1.0f * sc, py0 + hdr_h, pw - 2.0f * sc, ph - hdr_h - 1.0f * sc, prev_tex);
                }

                // Optional Cinema Safe Frame + Rule-of-Thirds Guides in Camera Preview Mode
                if (second_vp_mode == 0u && second_vp_show_guides) {
                    const f32 gx0 = px0 + 1.0f * sc, gy0 = py0 + hdr_h, gw = pw - 2.0f * sc, gh = ph - hdr_h - 1.0f * sc;
                    const Vec4 gcol{1.0f, 1.0f, 1.0f, 0.18f};
                    ui.line(gx0 + gw * 0.333f, gy0, gx0 + gw * 0.333f, gy0 + gh, 1.0f, gcol);
                    ui.line(gx0 + gw * 0.667f, gy0, gx0 + gw * 0.667f, gy0 + gh, 1.0f, gcol);
                    ui.line(gx0, gy0 + gh * 0.333f, gx0 + gw, gy0 + gh * 0.333f, 1.0f, gcol);
                    ui.line(gx0, gy0 + gh * 0.667f, gx0 + gw, gy0 + gh * 0.667f, 1.0f, gcol);
                    ui.rect_outline(gx0 + gw * 0.05f, gy0 + gh * 0.05f, gw * 0.90f, gh * 0.90f, 1.0f, {0.96f, 0.80f, 0.28f, 0.36f});
                }

                // Gather all CineCameras for quick < Cam 1/N > cycling
                std::vector<int> cam_indices;
                for (usize ei = 0; ei < entities.size(); ++ei) {
                    if (entities[ei].kind == EntityKind::CineCamera) cam_indices.push_back(static_cast<int>(ei));
                }
                int cam_slot_i = 0;
                for (usize ci = 0; ci < cam_indices.size(); ++ci) {
                    if (cam_indices[ci] == preview_camera_entity) { cam_slot_i = static_cast<int>(ci); break; }
                }

                // Crisp Secondary Viewport Header Bar
                ui.rect(px0 + 1.0f * sc, py0 + 1.0f * sc, pw - 2.0f * sc, hdr_h - 1.0f * sc, {0.062f, 0.072f, 0.096f, 0.98f});
                ui.rect(px0 + 1.0f * sc, py0 + hdr_h, pw - 2.0f * sc, 1.0f * sc, col_border);

                f32 hx = px0 + 6.0f * sc;
                const f32 hby = py0 + 3.0f * sc;
                const f32 hbh = hdr_h - 6.0f * sc;
                // Live green/violet indicator dot
                ui.circle_filled(hx + 4.0f * sc, py0 + hdr_h * 0.5f, 3.5f * sc,
                                 second_vp_mode == 0u ? Vec4{0.96f, 0.30f, 0.42f, 1.0f} : col_green, 8);
                hx += 12.0f * sc;

                // Mode Switcher Cycle Button ([CAM] / [FREE 3D] / [FRONT] / [RIGHT] / [TOP])
                static constexpr const char* kSecModes[5] = {"CAM", "FREE 3D", "FRONT", "RIGHT", "TOP"};
                const char* sec_mode_lbl = kSecModes[second_vp_mode % 5u];
                const f32 mbw = std::max(46.0f * sc, ui.measure_text(sec_mode_lbl, 9.8f * sc) + 18.0f * sc);
                if (uictx.button_at(hx, hby, mbw, hbh, sec_mode_lbl, true,
                                    second_vp_mode == 0u ? theme.domain_camera : col_accent, 9.8f,
                                    "Click to switch Secondary Viewport Mode (Camera Preview / Free 3D / Front / Right / Top)")) {
                    second_vp_mode = static_cast<u8>((second_vp_mode + 1u) % 5u);
                }
                hx += mbw + 4.0f * sc;

                // Camera Switcher (< CamName 35mm >) when in Cam Preview Mode
                if (second_vp_mode == 0u && !cam_indices.empty()) {
                    if (cam_indices.size() > 1u && uictx.button_at(hx, hby, 20.0f * sc, hbh, "<", false, col_muted, 10.0f, "Previous Camera")) {
                        cam_slot_i = (cam_slot_i + static_cast<int>(cam_indices.size()) - 1) % static_cast<int>(cam_indices.size());
                        preview_camera_entity = cam_indices[static_cast<usize>(cam_slot_i)];
                    }
                    if (cam_indices.size() > 1u) hx += 22.0f * sc;
                    const auto& ce = entities[static_cast<usize>(cam_indices[static_cast<usize>(cam_slot_i)])];
                    const std::string clbl = std::format("{} ({:.0f}mm)", ce.name, ce.camera->focal_mm);
                    const f32 clw = std::min(138.0f * sc, ui.measure_text(clbl, 10.0f * sc) + 18.0f * sc);
                    if (uictx.button_at(hx, hby, clw, hbh, renderer::ui_fit_label(ui, clbl, 10.0f * sc, clw - 14.0f * sc),
                                        selected == preview_camera_entity, theme.domain_camera, 10.0f, "Select this Camera in Inspector")) {
                        select_single(preview_camera_entity);
                    }
                    hx += clw + 2.0f * sc;
                    if (cam_indices.size() > 1u && uictx.button_at(hx, hby, 20.0f * sc, hbh, ">", false, col_muted, 10.0f, "Next Camera")) {
                        cam_slot_i = (cam_slot_i + 1) % static_cast<int>(cam_indices.size());
                        preview_camera_entity = cam_indices[static_cast<usize>(cam_slot_i)];
                    }
                    if (cam_indices.size() > 1u) hx += 22.0f * sc;
                }

                // Right Pane Independent Shading Mode Pill ([Lit v] / [Lit+W v] / [Wire v] / [Clay v] / [LookDev v])
                {
                    const u8 rm = second_vp_shading_mode % 5u;
                    const char* rslbl = kShadeLbls[rm];
                    const f32 rsw = std::max(54.0f * sc, ui.measure_text(rslbl, 9.8f * sc) + 26.0f * sc);
                    const f32 rsx = hx + 2.0f * sc;
                    const bool act_rm = (dual_shading_menu_pane_ == 1);
                    const bool hov_rm = !panel_input_blocked && (mx >= rsx && mx <= rsx + rsw && my >= hby && my <= hby + hbh);
                    if (rsx + rsw < px0 + pw - 34.0f * sc) {
                        ui.rect_rounded(rsx, hby, rsw, hbh, 5.0f * sc,
                                        act_rm ? col_selected : (hov_rm ? col_card_hi : col_card),
                                        renderer::ui_alpha(kShadeCols[rm], act_rm || hov_rm ? 0.95f : 0.65f), 1.0f * sc);
                        ui.text(rsx + 8.0f * sc, hby + (hbh - 9.8f * sc) * 0.5f, rslbl, 9.8f * sc,
                                (rm == 0u) ? col_text : kShadeCols[rm]);
                        ui.icon(renderer::UiIcon::ChevronDown, rsx + rsw - 9.0f * sc, hby + hbh * 0.5f, 9.0f * sc, col_muted);
                        if (hov_rm) {
                            uictx.set_tooltip("Right Viewport Render Mode (LMB: Choose Mode | RMB: Quick Cycle)");
                            if (ui_lmb_press) {
                                dual_shading_menu_pane_ = (dual_shading_menu_pane_ == 1) ? -1 : 1;
                                dual_shading_menu_x_ = rsx;
                                dual_shading_menu_y_ = hby + hbh + 4.0f * sc;
                                dual_shading_menu_hit_ = true;
                                open_vp_menu_ = -1;
                                open_top_menu_ = -1;
                            } else if (input.was_pressed(platform::MouseButton::Right)) {
                                second_vp_shading_mode = static_cast<u8>((second_vp_shading_mode + 1u) % 5u);
                            }
                        }
                        hx = rsx + rsw + 4.0f * sc;
                    }
                }

                // Right-aligned Header Action Controls: [Grid] [Align] [Swap] [X]
                const f32 close_bw = 24.0f * sc;
                f32 rx_h = px0 + pw - close_bw - 3.0f * sc;
                if (uictx.button_at(rx_h, hby, close_bw, hbh, "", false, col_danger, 9.5f, "Close Secondary Viewport -> Single 1x")) {
                    viewport_layout = ViewportLayout::Single;
                }
                ui.icon(renderer::UiIcon::Expand, rx_h + close_bw * 0.5f, hby + hbh * 0.5f, 10.5f * sc, col_text);
                const f32 swap_bw = std::max(48.0f * sc, ui.measure_text("Swap", 9.5f * sc) + 18.0f * sc);
                rx_h -= swap_bw + 4.0f * sc;
                if (rx_h > hx + 4.0f * sc && uictx.button_at(rx_h, hby, swap_bw, hbh, "Swap", false, col_accent, 9.5f, "Swap Work View <-> Secondary View")) {
                    second_vp_swap_req = true;
                }
                const f32 align_bw = std::max(48.0f * sc, ui.measure_text("Align", 9.5f * sc) + 18.0f * sc);
                rx_h -= align_bw + 4.0f * sc;
                if (second_vp_mode == 0u && rx_h > hx + 4.0f * sc && uictx.button_at(rx_h, hby, align_bw, hbh, "Align", false, col_amber, 9.5f, "Align Preview Camera to Left Work View [Ctrl+Alt+0]")) {
                    align_cam_to_view_req = true;
                }
                const f32 grid_bw = std::max(44.0f * sc, ui.measure_text("Grid", 9.5f * sc) + 18.0f * sc);
                rx_h -= grid_bw + 4.0f * sc;
                if (second_vp_mode == 0u && rx_h > hx + 4.0f * sc && uictx.button_at(rx_h, hby, grid_bw, hbh, "Grid", second_vp_show_guides, col_green, 9.5f, "Toggle Rule-of-Thirds & Film Safe Guides")) {
                    second_vp_show_guides = !second_vp_show_guides;
                }
            } else if (viewport_layout == ViewportLayout::Split2 || viewport_layout == ViewportLayout::Quad4) {
                // Crisp border around Main 3D Vulkan Pane
                ui.rect_outline(main_viewport_rect.x, main_viewport_rect.y, main_viewport_rect.z, main_viewport_rect.w,
                                1.5f * sc, renderer::ui_alpha(col_accent, 0.72f));

                auto draw_ortho_pane = [&](usize pane_idx, f32 px0, f32 py0, f32 pw, f32 ph) {
                    OrthoPaneState& st = ortho_panes_[pane_idx];
                    const bool hov_p = !panel_input_blocked && (mx >= px0 && mx <= px0 + pw && my >= py0 && my <= py0 + ph);
                    // Pan with RMB drag, zoom with mouse wheel inside this CAD pane!
                    if (hov_p) {
                        if (std::abs(input.wheel_delta()) > 0.01f) {
                            st.zoom = std::clamp(st.zoom * (input.wheel_delta() > 0.0f ? 1.15f : 0.87f), 3.0f, 140.0f);
                        }
                        if (input.is_down(platform::MouseButton::Right) || input.is_down(platform::MouseButton::Middle)) {
                            st.pan.x -= input.mouse_dx() / std::max(st.zoom, 1.0f);
                            st.pan.y += input.mouse_dy() / std::max(st.zoom, 1.0f);
                        }
                    }
                    ui.rect_rounded(px0, py0, pw, ph, 4.0f * sc, {0.036f, 0.042f, 0.056f, 1.00f},
                                    hov_p ? col_accent : col_border, 1.2f * sc);
                    const f32 hdr_h = 22.0f * sc;
                    ui.push_clip(px0 + 1.0f * sc, py0 + hdr_h, pw - 2.0f * sc, ph - hdr_h - 1.0f * sc);

                    const f32 cx = px0 + pw * 0.5f;
                    const f32 cy_p = py0 + hdr_h + (ph - hdr_h) * 0.5f;
                    auto to_2d = [&](const Vec3& wp) -> Vec2 {
                        f32 u = 0.0f, v = 0.0f;
                        if (st.axis == OrthoAxis::Top)        { u = wp.x; v = -wp.z; }
                        else if (st.axis == OrthoAxis::Front) { u = wp.x; v =  wp.y; }
                        else                                  { u = wp.z; v =  wp.y; }
                        return {cx + (u - st.pan.x) * st.zoom, cy_p - (v - st.pan.y) * st.zoom};
                    };

                    // 1. Metric CAD Grid (1m minor + 5m major + X/Y/Z origin axes)
                    const f32 step_m = (st.zoom < 10.0f) ? 5.0f : 1.0f;
                    const f32 half_u = (pw * 0.5f) / st.zoom + step_m;
                    const f32 half_v = ((ph - hdr_h) * 0.5f) / st.zoom + step_m;
                    const i32 u0 = static_cast<i32>(std::floor((st.pan.x - half_u) / step_m));
                    const i32 u1 = static_cast<i32>(std::ceil((st.pan.x + half_u) / step_m));
                    const i32 v0 = static_cast<i32>(std::floor((st.pan.y - half_v) / step_m));
                    const i32 v1 = static_cast<i32>(std::ceil((st.pan.y + half_v) / step_m));
                    for (i32 gi = u0; gi <= u1 && (u1 - u0) < 160; ++gi) {
                        const f32 gx = cx + (static_cast<f32>(gi) * step_m - st.pan.x) * st.zoom;
                        const bool maj = (gi % 5 == 0);
                        const Vec4 gcol = (gi == 0) ? Vec4{0.30f, 0.58f, 0.96f, 0.55f}
                                                    : (maj ? Vec4{1, 1, 1, 0.09f} : Vec4{1, 1, 1, 0.035f});
                        ui.line(gx, py0 + hdr_h, gx, py0 + ph, (gi == 0 ? 1.4f : 1.0f) * sc, gcol);
                    }
                    for (i32 gi = v0; gi <= v1 && (v1 - v0) < 160; ++gi) {
                        const f32 gy = cy_p - (static_cast<f32>(gi) * step_m - st.pan.y) * st.zoom;
                        const bool maj = (gi % 5 == 0);
                        const Vec4 gcol = (gi == 0) ? Vec4{0.92f, 0.34f, 0.34f, 0.55f}
                                                    : (maj ? Vec4{1, 1, 1, 0.09f} : Vec4{1, 1, 1, 0.035f});
                        ui.line(px0, gy, px0 + pw, gy, (gi == 0 ? 1.4f : 1.0f) * sc, gcol);
                    }

                    // 2. Wireframe 3D Entities (12-edge rotated OBB + Full Wireframe/Interior Pick + Click-Through Cycle + Direct 2D Move Drag!)
                    if (!lmb_down && ortho_drag_pane_ == static_cast<int>(pane_idx)) {
                        ortho_drag_pane_ = -1;
                        ortho_drag_undo_pushed_ = false;
                    }
                    struct OrthoHit {
                        int idx = -1;
                        int layer = 0; // 0 = foreground/light, 1 = ground/room shell
                        f32 score = 1e9f;
                    };
                    std::vector<OrthoHit> ortho_hits;
                    ortho_hits.reserve(16);
                    static constexpr int kEdges[12][2] = {
                        {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7}
                    };
                    auto seg_dist_2d = [](f32 px, f32 py, Vec2 a, Vec2 b) -> f32 {
                        const Vec2 ab{b.x - a.x, b.y - a.y};
                        const f32 ab2 = ab.x * ab.x + ab.y * ab.y;
                        const f32 t = ab2 > 1e-3f ? std::clamp(((px - a.x) * ab.x + (py - a.y) * ab.y) / ab2, 0.0f, 1.0f) : 0.0f;
                        return std::hypot(px - (a.x + ab.x * t), py - (a.y + ab.y * t));
                    };
                    const bool can_pick_ortho = hov_p && (lmb_press || rmb_short_click) && my > py0 + hdr_h;
                    const f32 pane_area = std::max(1.0f, pw * (ph - hdr_h));

                    // Axis mapping for this ortho plane: U = horizontal (+right), V = vertical (+up)
                    const int u_world_ax = (st.axis == OrthoAxis::Right) ? 2 : 0; // Top:X, Front:X, Right:Z
                    const int v_world_ax = (st.axis == OrthoAxis::Top)   ? 2 : 1; // Top:Z(inverted), Front:Y, Right:Y
                    const f32 v_world_sign = (st.axis == OrthoAxis::Top) ? -1.0f : 1.0f;
                    const char* u_lbl = (st.axis == OrthoAxis::Right) ? "Z" : "X";
                    const char* v_lbl = (st.axis == OrthoAxis::Top)   ? "Z" : "Y";
                    const Vec4 u_col  = (st.axis == OrthoAxis::Right) ? Vec4{0.28f, 0.60f, 0.98f, 0.96f} : Vec4{0.96f, 0.28f, 0.30f, 0.96f};
                    const Vec4 v_col  = (st.axis == OrthoAxis::Top)   ? Vec4{0.28f, 0.60f, 0.98f, 0.96f} : Vec4{0.26f, 0.88f, 0.44f, 0.96f};

                    // Pre-check 2D CAD Gizmo Hover on primary selected entity (so Gizmo arrows always take priority over body clicks!)
                    int hovered_2d_handle = -1; // 0=2D Plane/Uniform, 1=U-axis, 2=V-axis, 3=Rotate Ring, 4=ScaleU, 5=ScaleV, 6=ScaleUniform
                    Vec2 sel_c2{0.0f, 0.0f};
                    bool has_2d_gizmo = false;
                    if (!inspect_sky && !inspect_camera && selected >= 0 && selected < static_cast<int>(entities.size())) {
                        const auto& se = entities[static_cast<usize>(selected)];
                        if (se.visible && !se.locked && (clay_scene || !se.is_static_village) && se.kind != EntityKind::Terrain) {
                            has_2d_gizmo = true;
                            sel_c2 = to_2d(se.world_center());
                            if (hov_p && my > py0 + hdr_h && !panel_input_blocked) {
                                const f32 glen = 58.0f * sc;
                                const f32 d_u = seg_dist_2d(mx, my, sel_c2, {sel_c2.x + glen, sel_c2.y});
                                const f32 d_v = seg_dist_2d(mx, my, sel_c2, {sel_c2.x, sel_c2.y - glen});
                                const f32 d_c = std::hypot(mx - sel_c2.x, my - sel_c2.y);
                                if (gizmo_mode == GizmoMode::Move) {
                                    const f32 ps = 16.0f * sc;
                                    const bool in_plane_sq = (mx >= sel_c2.x + 2.0f * sc && mx <= sel_c2.x + ps + 2.0f * sc &&
                                                              my <= sel_c2.y - 2.0f * sc && my >= sel_c2.y - ps - 2.0f * sc);
                                    if (in_plane_sq || d_c <= 9.0f * sc) hovered_2d_handle = 0;
                                    else if (d_u <= 12.0f * sc && d_u <= d_v) hovered_2d_handle = 1;
                                    else if (d_v <= 12.0f * sc) hovered_2d_handle = 2;
                                } else if (gizmo_mode == GizmoMode::Rotate) {
                                    const f32 ring_r = 42.0f * sc;
                                    if (std::abs(d_c - ring_r) <= 11.0f * sc) hovered_2d_handle = 3;
                                } else if (gizmo_mode == GizmoMode::Scale) {
                                    if (d_c <= 11.0f * sc) hovered_2d_handle = 6;
                                    else if (d_u <= 12.0f * sc && d_u <= d_v) hovered_2d_handle = 4;
                                    else if (d_v <= 12.0f * sc) hovered_2d_handle = 5;
                                }
                            }
                        }
                    }

                    for (usize ei = 0; ei < entities.size(); ++ei) {
                        const auto& e = entities[ei];
                        if (!e.visible) continue;
                        const bool is_sel = (!inspect_sky && !inspect_camera && is_entity_selected(static_cast<int>(ei)));
                        const bool is_primary = (!inspect_sky && !inspect_camera && static_cast<int>(ei) == selected);
                        const bool pickable = !e.locked && (clay_scene || !e.is_static_village) && e.kind != EntityKind::Terrain;
                        const Vec3 wc = e.world_center();
                        const Vec2 c2 = to_2d(wc);

                        if (e.kind == EntityKind::PointLight) {
                            const Vec4 lc = is_sel ? col_accent : Vec4{1.0f, 0.82f, 0.30f, 0.72f};
                            ui.circle_filled(c2.x, c2.y, (is_sel ? 5.0f : 4.0f) * sc, lc, 12);
                            ui.circle_outline(c2.x, c2.y, std::clamp(e.light->range * st.zoom * 0.25f, 8.0f * sc, 90.0f * sc),
                                              (is_sel ? 1.5f : 1.0f) * sc, renderer::ui_alpha(lc, is_sel ? 0.55f : 0.32f), 20);
                            if (can_pick_ortho && pickable) {
                                const f32 d = std::hypot(mx - c2.x, my - c2.y);
                                if (d <= 14.0f * sc) ortho_hits.push_back({static_cast<int>(ei), 0, d});
                            }
                            continue;
                        }
                        if (e.kind == EntityKind::CineCamera && show_camera_debug) {
                            const Vec3 cf = e.forward_dir(), cr = e.right_dir(), cu = e.up_dir();
                            const f32 fd = 2.4f;
                            const Vec2 f0 = to_2d(e.position + cf * fd - cr * 0.9f + cu * 0.55f);
                            const Vec2 f1 = to_2d(e.position + cf * fd + cr * 0.9f + cu * 0.55f);
                            const Vec2 f2 = to_2d(e.position + cf * fd + cr * 0.9f - cu * 0.55f);
                            const Vec2 f3 = to_2d(e.position + cf * fd - cr * 0.9f - cu * 0.55f);
                            const Vec4 cc = is_sel ? col_accent : theme.domain_camera;
                            ui.line(c2.x, c2.y, f0.x, f0.y, 1.3f * sc, cc);
                            ui.line(c2.x, c2.y, f1.x, f1.y, 1.3f * sc, cc);
                            ui.line(c2.x, c2.y, f2.x, f2.y, 1.3f * sc, cc);
                            ui.line(c2.x, c2.y, f3.x, f3.y, 1.3f * sc, cc);
                            ui.line(f0.x, f0.y, f1.x, f1.y, 1.1f * sc, cc);
                            ui.line(f1.x, f1.y, f2.x, f2.y, 1.1f * sc, cc);
                            ui.line(f2.x, f2.y, f3.x, f3.y, 1.1f * sc, cc);
                            ui.line(f3.x, f3.y, f0.x, f0.y, 1.1f * sc, cc);
                            ui.circle_filled(c2.x, c2.y, 4.5f * sc, cc, 12);
                            if (can_pick_ortho && pickable && std::hypot(mx - c2.x, my - c2.y) <= 15.0f * sc) {
                                ortho_hits.push_back({static_cast<int>(ei), 0, std::hypot(mx - c2.x, my - c2.y)});
                            }
                            continue;
                        }
                        const Mat4 M = e.model_matrix();
                        Vec2 corners[8];
                        f32 min_x = 1e9f, max_x = -1e9f, min_y = 1e9f, max_y = -1e9f;
                        for (int ci = 0; ci < 8; ++ci) {
                            const Vec3 lp{
                                e.local_center.x + ((ci & 1) ? e.half_extents.x : -e.half_extents.x),
                                e.local_center.y + ((ci & 2) ? e.half_extents.y : -e.half_extents.y),
                                e.local_center.z + ((ci & 4) ? e.half_extents.z : -e.half_extents.z),
                            };
                            const Vec4 wp = M * Vec4{lp.x, lp.y, lp.z, 1.0f};
                            corners[ci] = to_2d({wp.x, wp.y, wp.z});
                            min_x = std::min(min_x, corners[ci].x);
                            max_x = std::max(max_x, corners[ci].x);
                            min_y = std::min(min_y, corners[ci].y);
                            max_y = std::max(max_y, corners[ci].y);
                        }
                        const Vec4 wc_col = is_primary ? col_accent
                                          : (is_sel ? Vec4{0.32f, 0.72f, 1.0f, 0.90f}
                                                    : (e.is_static_village ? Vec4{0.42f, 0.68f, 0.88f, 0.48f}
                                                                           : Vec4{0.34f, 0.84f, 0.66f, 0.62f}));
                        const f32 lw_e = (is_primary ? 2.0f : (is_sel ? 1.5f : 1.0f)) * sc;
                        f32 min_edge_d = 1e9f;
                        for (const auto& ed : kEdges) {
                            ui.line(corners[ed[0]].x, corners[ed[0]].y, corners[ed[1]].x, corners[ed[1]].y, lw_e, wc_col);
                            if (can_pick_ortho && pickable) {
                                min_edge_d = std::min(min_edge_d, seg_dist_2d(mx, my, corners[ed[0]], corners[ed[1]]));
                            }
                        }
                        if (is_sel && !is_primary) {
                            ui.circle_filled(c2.x, c2.y, 3.2f * sc, Vec4{0.32f, 0.72f, 1.0f, 0.95f}, 10);
                        }
                        if (can_pick_ortho && pickable) {
                            const f32 pad_hit = 6.0f * sc;
                            const bool inside_box = (mx >= min_x - pad_hit && mx <= max_x + pad_hit &&
                                                     my >= min_y - pad_hit && my <= max_y + pad_hit);
                            const f32 cdist = std::hypot(mx - c2.x, my - c2.y);
                            if (min_edge_d <= 9.0f * sc || inside_box || cdist <= 12.0f * sc) {
                                const f32 area = std::max(1.0f, (max_x - min_x) * (max_y - min_y));
                                const bool is_ground = (e.kind == EntityKind::Plane) ||
                                                       ((e.half_extents.y * std::abs(e.scale.y) < 0.35f) && (e.bounding_radius() > 10.0f));
                                const bool is_shell = (area > pane_area * 0.55f);
                                const int layer = (is_ground || is_shell) ? 1 : 0;
                                const f32 score = std::sqrt(area) * 0.35f + std::min(min_edge_d, cdist);
                                ortho_hits.push_back({static_cast<int>(ei), layer, score});
                            }
                        }
                    }

                    // Draw Glowing Emerald Surface Contact Line in 2D Ortho whenever Surface Contact Lock snaps!
                    if (surface_contact_.timer > 0.0f) {
                        const f32 a_sc = std::clamp(surface_contact_.timer / 0.22f, 0.0f, 1.0f);
                        const Vec4 lc{0.231f, 0.941f, 0.569f, 0.95f * a_sc};
                        const Vec3 c = surface_contact_.center;
                        const Vec3 h = surface_contact_.half_size;
                        const Vec2 p0 = to_2d(c - h);
                        const Vec2 p1 = to_2d(c + h);
                        ui.line(p0.x, p0.y, p1.x, p1.y, 3.0f * sc, lc);
                        const Vec2 cp = to_2d(c);
                        ui.circle_filled(cp.x, cp.y, 4.0f * sc, lc, 10);
                    }

                    // 2B. FULL 2D CAD TRANSFORM GIZMO RENDERING (Move Arrows + 2D Plane Square | Rotate Ring | Scale Cubes!)
                    if (has_2d_gizmo) {
                        const f32 glen = 58.0f * sc;
                        const bool act_this = (ortho_drag_pane_ == static_cast<int>(pane_idx));
                        const Vec4 hi_col{1.0f, 0.95f, 0.40f, 1.0f};
                        if (gizmo_mode == GizmoMode::Move) {
                            const bool hi_u = (hovered_2d_handle == 1 || (act_this && ortho_drag_mode_ == 1));
                            const bool hi_v = (hovered_2d_handle == 2 || (act_this && ortho_drag_mode_ == 2));
                            const bool hi_p = (hovered_2d_handle == 0 || (act_this && ortho_drag_mode_ == 0));
                            // Center 2D Free-Move Plane Square Handle (Unreal/Blender CAD hallmark!)
                            const f32 ps = 15.0f * sc;
                            ui.rect_rounded(sel_c2.x + 2.0f * sc, sel_c2.y - ps - 2.0f * sc, ps, ps, 2.0f * sc,
                                            hi_p ? Vec4{1.0f, 0.95f, 0.40f, 0.42f} : Vec4{0.20f, 0.72f, 1.0f, 0.20f},
                                            hi_p ? hi_col : Vec4{0.35f, 0.78f, 1.0f, 0.82f}, 1.3f * sc);
                            // U-Axis Arrow (+Right)
                            const Vec4 cu = hi_u ? hi_col : u_col;
                            ui.line(sel_c2.x, sel_c2.y, sel_c2.x + glen, sel_c2.y, (hi_u ? 3.8f : 2.6f) * sc, cu);
                            ui.triangle(sel_c2.x + glen + 11.0f * sc, sel_c2.y,
                                        sel_c2.x + glen - 1.0f * sc,  sel_c2.y - 5.5f * sc,
                                        sel_c2.x + glen - 1.0f * sc,  sel_c2.y + 5.5f * sc, cu);
                            ui.text(sel_c2.x + glen + 14.0f * sc, sel_c2.y - 6.0f * sc, u_lbl, 11.5f * sc, cu);
                            // V-Axis Arrow (+Up)
                            const Vec4 cv = hi_v ? hi_col : v_col;
                            ui.line(sel_c2.x, sel_c2.y, sel_c2.x, sel_c2.y - glen, (hi_v ? 3.8f : 2.6f) * sc, cv);
                            ui.triangle(sel_c2.x,              sel_c2.y - glen - 11.0f * sc,
                                        sel_c2.x - 5.5f * sc,  sel_c2.y - glen + 1.0f * sc,
                                        sel_c2.x + 5.5f * sc,  sel_c2.y - glen + 1.0f * sc, cv);
                            ui.text(sel_c2.x - 4.0f * sc, sel_c2.y - glen - 24.0f * sc, v_lbl, 11.5f * sc, cv);
                        } else if (gizmo_mode == GizmoMode::Rotate) {
                            const bool hi_r = (hovered_2d_handle == 3 || (act_this && ortho_drag_mode_ == 3));
                            const Vec4 rc = hi_r ? hi_col
                                                 : (st.axis == OrthoAxis::Top ? Vec4{0.26f, 0.88f, 0.44f, 0.95f}
                                                    : (st.axis == OrthoAxis::Front ? Vec4{0.28f, 0.60f, 0.98f, 0.95f}
                                                                                   : Vec4{0.96f, 0.28f, 0.30f, 0.95f}));
                            ui.circle_outline(sel_c2.x, sel_c2.y, 42.0f * sc, (hi_r ? 3.6f : 2.4f) * sc, rc, 32);
                            ui.text(sel_c2.x + 46.0f * sc, sel_c2.y - 6.0f * sc,
                                    st.axis == OrthoAxis::Top ? "ROT Y" : (st.axis == OrthoAxis::Front ? "ROT Z" : "ROT X"),
                                    10.5f * sc, rc);
                        } else if (gizmo_mode == GizmoMode::Scale) {
                            const bool hi_u = (hovered_2d_handle == 4 || (act_this && ortho_drag_mode_ == 4));
                            const bool hi_v = (hovered_2d_handle == 5 || (act_this && ortho_drag_mode_ == 5));
                            const bool hi_s = (hovered_2d_handle == 6 || (act_this && ortho_drag_mode_ == 6));
                            const Vec4 cu = hi_u ? hi_col : u_col;
                            const Vec4 cv = hi_v ? hi_col : v_col;
                            const f32 bs = 9.0f * sc;
                            ui.line(sel_c2.x, sel_c2.y, sel_c2.x + glen, sel_c2.y, (hi_u ? 3.6f : 2.4f) * sc, cu);
                            ui.rect_rounded(sel_c2.x + glen - bs * 0.5f, sel_c2.y - bs * 0.5f, bs, bs, 2.0f * sc, cu);
                            ui.line(sel_c2.x, sel_c2.y, sel_c2.x, sel_c2.y - glen, (hi_v ? 3.6f : 2.4f) * sc, cv);
                            ui.rect_rounded(sel_c2.x - bs * 0.5f, sel_c2.y - glen - bs * 0.5f, bs, bs, 2.0f * sc, cv);
                            ui.rect_rounded(sel_c2.x - 6.0f * sc, sel_c2.y - 6.0f * sc, 12.0f * sc, 12.0f * sc, 2.5f * sc,
                                            hi_s ? hi_col : Vec4{0.96f, 0.96f, 1.0f, 0.92f});
                        }
                        ui.circle_filled(sel_c2.x, sel_c2.y, 4.5f * sc, {0.98f, 0.98f, 1.0f, 0.96f}, 10);
                        ui.circle_outline(sel_c2.x, sel_c2.y, 6.2f * sc, 1.4f * sc, {0.08f, 0.12f, 0.20f, 0.95f}, 10);
                    }

                    // Helper to arm 2D Gizmo/Body Drag cleanly
                    auto arm_ortho_drag = [&](int mode) {
                        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;
                        const auto& se = entities[static_cast<usize>(selected)];
                        if (se.locked) return;
                        ortho_drag_pane_ = static_cast<int>(pane_idx);
                        ortho_drag_mode_ = mode;
                        ortho_drag_undo_pushed_ = false;
                        ortho_drag_start_mouse_ = {mx, my};
                        ortho_drag_start_pos_ = se.position;
                        ortho_drag_start_rot_ = se.rotation_deg;
                        ortho_drag_start_quat_ = se.orientation();
                        ortho_drag_start_was_quat_ = se.quat_is_current();
                        ortho_drag_start_scale_ = se.scale;
                        ortho_drag_start_angle_ = std::atan2(my - sel_c2.y, mx - sel_c2.x);
                        ortho_rot_prev_angle_ = ortho_drag_start_angle_;
                        ortho_rot_accum_ = 0.0f;
                        ortho_drag_multi_starts_.clear();
                        for (int midx : multi_selected_) {
                            if (midx >= 0 && midx < static_cast<int>(entities.size())) {
                                ortho_drag_multi_starts_[midx] = entities[static_cast<usize>(midx)].position;
                            }
                        }
                    };

                    // Resolve 2D Gizmo Press -> Selection -> Right-Click Context Menu
                    if (can_pick_ortho && lmb_press && !lmb_dbl && hovered_2d_handle >= 0 && !ctrl) {
                        arm_ortho_drag(hovered_2d_handle);
                    } else if (can_pick_ortho) {
                        std::sort(ortho_hits.begin(), ortho_hits.end(), [](const OrthoHit& a, const OrthoHit& b) {
                            if (a.layer != b.layer) return a.layer < b.layer;
                            return a.score < b.score;
                        });
                        if (!ortho_hits.empty()) {
                            const bool same_spot = lmb_press && std::hypot(mx - ortho_last_pick_mx_, my - ortho_last_pick_my_) <= 6.0f;
                            int chosen = ortho_hits[0].idx;
                            if (same_spot && ortho_hits.size() > 1) {
                                for (usize k = 0; k < ortho_hits.size(); ++k) {
                                    if (ortho_hits[k].idx == selected) {
                                        chosen = ortho_hits[(k + 1) % ortho_hits.size()].idx;
                                        break;
                                    }
                                }
                            }
                            if (rmb_short_click) {
                                if (!is_entity_selected(chosen)) select_single(chosen);
                                else selected = chosen;
                                sync_tab(InspectorTab::Object);
                                show_ctx_menu_ = true;
                                ctx_menu_pos_ = {mx, my};
                                ctx_spawn_world_ = entities[static_cast<usize>(chosen)].position;
                                ctx_opened_this_frame_ = true;
                                open_top_menu_ = -1;
                                open_vp_menu_ = -1;
                                show_play_menu_ = false;
                            } else {
                                ortho_last_pick_mx_ = mx;
                                ortho_last_pick_my_ = my;
                                if (ctrl) {
                                    toggle_multi_select(chosen);
                                    toast(std::format("Selected {} object(s)", std::max<usize>(1u, multi_selected_.size())));
                                } else {
                                    if (!is_entity_selected(chosen) || same_spot) select_single(chosen);
                                    else selected = chosen;
                                }
                                sync_tab(InspectorTab::Object);
                                if (lmb_dbl && !ctrl) {
                                    focus_entity(chosen, &cam.position);
                                } else if (!ctrl) {
                                    arm_ortho_drag(0);
                                }
                            }
                        } else if (rmb_short_click) {
                            // Compute world point under cursor in this ortho pane for Quick-Spawn!
                            const f32 wu = st.pan.x + (mx - cx) / std::max(st.zoom, 1.0f);
                            const f32 wv = st.pan.y - (my - cy_p) / std::max(st.zoom, 1.0f);
                            Vec3 sp_w{0.0f, 0.5f, 0.0f};
                            if (st.axis == OrthoAxis::Top)        sp_w = {wu, ground_height_at(wu, -wv) + 0.5f, -wv};
                            else if (st.axis == OrthoAxis::Front) sp_w = {wu, wv, 0.0f};
                            else                                  sp_w = {0.0f, wv, wu};
                            show_ctx_menu_ = true;
                            ctx_menu_pos_ = {mx, my};
                            ctx_spawn_world_ = sp_w;
                            ctx_opened_this_frame_ = true;
                            open_top_menu_ = -1;
                            open_vp_menu_ = -1;
                            show_play_menu_ = false;
                        } else if (!ctrl) {
                            clear_multi_select();
                            ortho_last_pick_mx_ = -1e5f;
                            ortho_last_pick_my_ = -1e5f;
                        }
                    }

                    // Active 1:1 2D CAD Gizmo Drag (Move with Surface Contact Lock | Rotate | Scale!)
                    if (ortho_drag_pane_ == static_cast<int>(pane_idx) && lmb_down &&
                        selected >= 0 && selected < static_cast<int>(entities.size())) {
                        const f32 dx_px = mx - ortho_drag_start_mouse_.x;
                        const f32 dy_px = my - ortho_drag_start_mouse_.y;
                        const f32 deadzone = (ortho_drag_mode_ == 0) ? (4.0f * sc) : (1.5f * sc);
                        if (std::hypot(dx_px, dy_px) >= deadzone || ortho_drag_undo_pushed_) {
                            if (!ortho_drag_undo_pushed_) {
                                push_undo();
                                ortho_drag_undo_pushed_ = true;
                            }
                            auto& sel_ent = entities[static_cast<usize>(selected)];
                            if (ortho_drag_mode_ <= 2) {
                                // Move (0 = 2D Plane, 1 = U-axis only, 2 = V-axis only) with Non-Penetrating Surface Contact Lock!
                                const f32 sens = shift ? 0.25f : 1.0f;
                                f32 du = (ortho_drag_mode_ == 2) ? 0.0f : ((dx_px / std::max(st.zoom, 1.0f)) * sens);
                                f32 dv = (ortho_drag_mode_ == 1) ? 0.0f : (-(dy_px / std::max(st.zoom, 1.0f)) * sens);
                                if (snap_enabled) {
                                    // Grid snap the absolute world coordinate (UE), not the drag delta
                                    if (ortho_drag_mode_ != 2) {
                                        const f32 s0 = vec3_comp(ortho_drag_start_pos_, u_world_ax);
                                        du = snap_move_coord(s0 + du) - s0;
                                    }
                                    if (ortho_drag_mode_ != 1) {
                                        const f32 s0 = vec3_comp(ortho_drag_start_pos_, v_world_ax);
                                        dv = (snap_move_coord(s0 + dv * v_world_sign) - s0) * v_world_sign;
                                    }
                                }
                                f32 wu_delta = du;
                                f32 wv_delta = dv * v_world_sign;
                                Vec3 base_pos = ortho_drag_start_pos_;
                                if (std::abs(wu_delta) > 1e-6f) {
                                    wu_delta = resolve_surface_snap_axis(selected, u_world_ax, base_pos, wu_delta, alt);
                                    vec3_set_comp(base_pos, u_world_ax, vec3_comp(base_pos, u_world_ax) + wu_delta);
                                }
                                if (std::abs(wv_delta) > 1e-6f) {
                                    wv_delta = resolve_surface_snap_axis(selected, v_world_ax, base_pos, wv_delta, alt);
                                    vec3_set_comp(base_pos, v_world_ax, vec3_comp(base_pos, v_world_ax) + wv_delta);
                                }
                                const Vec3 move_vec = base_pos - ortho_drag_start_pos_;
                                sel_ent.position = base_pos;
                                sync_group_transform(sel_ent);
                                for (const auto& [midx, mstart] : ortho_drag_multi_starts_) {
                                    if (midx == selected || midx < 0 || midx >= static_cast<int>(entities.size())) continue;
                                    auto& me = entities[static_cast<usize>(midx)];
                                    if (!me.locked) {
                                        me.position = mstart + move_vec;
                                        sync_group_transform(me);
                                    }
                                }
                            } else if (ortho_drag_mode_ == 3) {
                                // 2D Rotate Ring around ortho normal axis
                                // Unwrapped angle: accumulate per-frame steps so a drag can go past 180 deg without flipping
                                const f32 cur_ang = std::atan2(my - sel_c2.y, mx - sel_c2.x);
                                f32 d_ang = cur_ang - ortho_rot_prev_angle_;
                                while (d_ang >  math::kPi) d_ang -= 2.0f * math::kPi;
                                while (d_ang < -math::kPi) d_ang += 2.0f * math::kPi;
                                ortho_rot_prev_angle_ = cur_ang;
                                ortho_rot_accum_ += d_ang;
                                f32 deg = -math::degrees(ortho_rot_accum_) * (shift ? 0.25f : 1.0f);
                                deg = snap_rotation_deg(deg, ctrl);
                                const int rot_ax = (st.axis == OrthoAxis::Top) ? 1 : (st.axis == OrthoAxis::Front ? 2 : 0);
                                rotate_entity_world(sel_ent, ortho_drag_start_rot_, ortho_drag_start_quat_,
                                                    ortho_drag_start_was_quat_, rot_ax, deg);
                                sync_group_transform(sel_ent);
                            } else {
                                // 2D Scale (4=U, 5=V, 6=Uniform)
                                const f32 drag_s = (ortho_drag_mode_ == 4) ? dx_px
                                                 : (ortho_drag_mode_ == 5 ? -dy_px : (dx_px - dy_px) * 0.7f);
                                f32 factor = std::exp(std::clamp(drag_s / std::max(72.0f * sc, 20.0f), -4.0f, 4.0f));
                                if (scale_snap_enabled) {
                                    // Snap the dragged axis value to the scale step, keep proportions via the factor
                                    const int bax = (ortho_drag_mode_ == 5) ? v_world_ax : u_world_ax;
                                    const f32 base = std::max(vec3_comp(ortho_drag_start_scale_, bax), 1e-4f);
                                    factor = snap_scale_value(base, base * factor) / base;
                                }
                                if (sel_ent.scale_uniform || ortho_drag_mode_ == 6 || shift) {
                                    sel_ent.scale = {std::clamp(ortho_drag_start_scale_.x * factor, 0.01f, 500.0f),
                                                     std::clamp(ortho_drag_start_scale_.y * factor, 0.01f, 500.0f),
                                                     std::clamp(ortho_drag_start_scale_.z * factor, 0.01f, 500.0f)};
                                } else {
                                    sel_ent.scale = ortho_drag_start_scale_;
                                    const int sax = (ortho_drag_mode_ == 4) ? u_world_ax : v_world_ax;
                                    vec3_set_comp(sel_ent.scale, sax, std::clamp(vec3_comp(ortho_drag_start_scale_, sax) * factor, 0.01f, 500.0f));
                                }
                                sync_group_transform(sel_ent);
                            }
                            world.invalidate_contact_ao();
                        }
                    }

                    // 3. Optional Editor Viewport Camera Frustum (OFF by default so 2D CAD views stay super clean!)
                    if (show_editor_cam_in_ortho) {
                        const Vec3 cf = math::normalize(cam.target - cam.position);
                        const Vec3 cr = math::normalize(math::cross(cf, cam.up));
                        const Vec3 cu = math::cross(cr, cf);
                        const f32 fd = 4.5f;
                        const f32 hh = std::tan(cam.fov_y * 0.5f) * fd;
                        const f32 hw = hh * aspect;
                        const Vec2 cp = to_2d(cam.position);
                        const Vec2 f0 = to_2d(cam.position + cf * fd - cr * hw + cu * hh);
                        const Vec2 f1 = to_2d(cam.position + cf * fd + cr * hw + cu * hh);
                        const Vec2 f2 = to_2d(cam.position + cf * fd + cr * hw - cu * hh);
                        const Vec2 f3 = to_2d(cam.position + cf * fd - cr * hw - cu * hh);
                        const Vec4 ccol = theme.domain_camera;
                        ui.line(cp.x, cp.y, f0.x, f0.y, 1.3f * sc, ccol);
                        ui.line(cp.x, cp.y, f1.x, f1.y, 1.3f * sc, ccol);
                        ui.line(cp.x, cp.y, f2.x, f2.y, 1.3f * sc, ccol);
                        ui.line(cp.x, cp.y, f3.x, f3.y, 1.3f * sc, ccol);
                        ui.line(f0.x, f0.y, f1.x, f1.y, 1.1f * sc, renderer::ui_alpha(ccol, 0.7f));
                        ui.line(f1.x, f1.y, f2.x, f2.y, 1.1f * sc, renderer::ui_alpha(ccol, 0.7f));
                        ui.line(f2.x, f2.y, f3.x, f3.y, 1.1f * sc, renderer::ui_alpha(ccol, 0.7f));
                        ui.line(f3.x, f3.y, f0.x, f0.y, 1.1f * sc, renderer::ui_alpha(ccol, 0.7f));
                        ui.circle_filled(cp.x, cp.y, 4.2f * sc, ccol, 12);
                    }
                    ui.pop_clip();

                    // 4. Per-Pane Crisp Header Bar ([TOP | FRONT | RIGHT] + WIREFRAME badge + [1x] maximize)
                    ui.rect(px0 + 1.0f * sc, py0 + 1.0f * sc, pw - 2.0f * sc, hdr_h, {0.065f, 0.075f, 0.098f, 0.96f});
                    ui.rect(px0 + 1.0f * sc, py0 + hdr_h, pw - 2.0f * sc, 1.0f * sc, col_border);
                    const char* ax_lbl = st.axis == OrthoAxis::Top ? "TOP (XZ)  |  WIREFRAME"
                                       : (st.axis == OrthoAxis::Front ? "FRONT (XY)  |  WIREFRAME"
                                                                      : "RIGHT (ZY)  |  WIREFRAME");
                    ui.text(px0 + 8.0f * sc, py0 + 4.0f * sc, ax_lbl, 10.5f * sc, renderer::kNovaStudioTheme.accent_text);
                    const f32 ax_bw = 42.0f * sc;
                    const f32 max_bw = 24.0f * sc;
                    const f32 max_bx = px0 + pw - max_bw - 3.0f * sc;
                    const f32 max_by = py0 + 2.0f * sc;
                    const f32 max_bh = hdr_h - 4.0f * sc;
                    if (uictx.button_at(max_bx - ax_bw - 4.0f * sc, max_by, ax_bw, max_bh,
                                        "AXIS", false, col_accent, 9.5f, "Switch Orthographic Axis (Top / Front / Right)")) {
                        st.axis = static_cast<OrthoAxis>((static_cast<u8>(st.axis) + 1u) % 3u);
                    }
                    if (uictx.button_at(max_bx, max_by, max_bw, max_bh,
                                        "", false, col_muted, 9.5f, "Return to Single Full Viewport")) {
                        viewport_layout = ViewportLayout::Single;
                    }
                    ui.icon(renderer::UiIcon::Expand, max_bx + max_bw * 0.5f, max_by + max_bh * 0.5f, 10.5f * sc, col_text);
                };

                if (viewport_layout == ViewportLayout::Split2) {
                    draw_ortho_pane(0, vp_x0 + quad_lw + split_gap, split_top, quad_rw, split_h);
                    // Resizable vertical divider bar (drag left/right, double-click to reset)
                    const f32 qvx = vp_x0 + quad_lw + split_gap * 0.5f;
                    const bool qv_act = (hov_split_quad_v || active_dock_splitter == 6);
                    ui.rect_rounded(qvx - 1.25f * sc, split_top + 4.0f * sc, 2.5f * sc, std::max(24.0f * sc, split_h - 8.0f * sc),
                                    1.25f * sc, qv_act ? col_accent : renderer::ui_alpha(col_border_hi, 0.70f));
                    if (qv_act) {
                        ui.rect_rounded(qvx - 2.5f * sc, split_top + split_h * 0.5f - 22.0f * sc, 5.0f * sc, 44.0f * sc, 2.5f * sc, col_accent);
                    }
                } else {
                    draw_ortho_pane(0, vp_x0 + quad_lw + split_gap, split_top, quad_rw, quad_th);
                    draw_ortho_pane(1, vp_x0, split_top + quad_th + split_gap, quad_lw, quad_bh);
                    draw_ortho_pane(2, vp_x0 + quad_lw + split_gap, split_top + quad_th + split_gap, quad_rw, quad_bh);
                    // Resizable 4-Quad dividers: vertical (left/right), horizontal (up/down), & center '+' 2D drag handle!
                    const f32 qvx = vp_x0 + quad_lw + split_gap * 0.5f;
                    const f32 qhy = split_top + quad_th + split_gap * 0.5f;
                    const bool qc_act = (hov_split_quad_c || active_dock_splitter == 8);
                    const bool qv_act = qc_act || hov_split_quad_v || (active_dock_splitter == 6);
                    const bool qh_act = qc_act || hov_split_quad_h || (active_dock_splitter == 7);
                    ui.rect_rounded(qvx - 1.25f * sc, split_top + 2.0f * sc, 2.5f * sc, std::max(24.0f * sc, split_h - 4.0f * sc),
                                    1.25f * sc, qv_act ? col_accent : renderer::ui_alpha(col_border_hi, 0.65f));
                    ui.rect_rounded(vp_x0 + 2.0f * sc, qhy - 1.25f * sc, std::max(24.0f * sc, split_w - 4.0f * sc), 2.5f * sc,
                                    1.25f * sc, qh_act ? col_accent : renderer::ui_alpha(col_border_hi, 0.65f));
                    const f32 kr = (qc_act ? 6.5f : 4.0f) * sc;
                    ui.rect_rounded(qvx - kr, qhy - kr, kr * 2.0f, kr * 2.0f, kr,
                                    qc_act ? col_accent : renderer::ui_alpha(col_border_hi, 0.85f),
                                    qc_act ? col_text : col_border, 1.0f * sc);
                }
            }

            // B. Top-Center Violet Cinema Pilot Frame Banner (only when piloting a Cinema Camera!)
            if (camera_rig.pilot_camera) {
                ui.rect_outline(vp_x0, vp_y0, (active_vp_x1 - vp_x0), (vp_y1 - vp_y0), 2.0f * sc, renderer::ui_alpha(theme.domain_camera, 0.55f));
            }

            // C. Top-Right Compact Render Mode Badge + Standalone NextGen PT Toggle Button (anchored to active_vp_x1 so Split View never hides them!)
            {
                const f32 avail_hud_w = std::max(0.0f, active_vp_x1 - vx - 12.0f * sc);
                const bool compact_hud = (avail_hud_w < 270.0f * sc);

                const bool pt_live = render_controls.path_tracing && world.path_tracing_ready();
                const std::string rm_lbl =
                    render_controls.path_tracing
                        ? (pt_live
                               ? (compact_hud
                                      ? std::format("{} ({})", render_controls.pt_denoise ? "PT" : "RAW", world.stats().pt_samples)
                                      : std::format("{} ({} SPP)", render_controls.pt_denoise ? "Path Tracing" : "RAW Reference PT",
                                                    world.stats().pt_samples))
                               : (compact_hud ? "PT..." : "PT Compiling..."))
                        : (render_controls.ray_tracing
                               ? (render_controls.pure_rt ? (compact_hud ? "Pure" : "Pure RT") : (compact_hud ? "Hybrid" : "Hybrid RT"))
                               : "Raster");
                // Measure a stable template width while SPP ticks every frame so the pill never jitters horizontally!
                const std::string_view rm_width_ref = pt_live
                    ? (compact_hud
                           ? (render_controls.pt_denoise ? std::string_view("PT (9999)") : std::string_view("RAW (9999)"))
                           : (render_controls.pt_denoise ? std::string_view("Path Tracing (9999 SPP)") : std::string_view("RAW Reference PT (9999 SPP)")))
                    : std::string_view(rm_lbl);
                const f32 rm_w = std::max((compact_hud ? 56.0f : 84.0f) * sc,
                    std::max(ui.measure_text(rm_lbl, 11.5f * sc), ui.measure_text(rm_width_ref, 11.5f * sc)) + 16.0f * sc);
                const f32 rx_hud = active_vp_x1 - rm_w - 8.0f * sc;
                tutorial_.register_anchor("viewport.render_mode", {rx_hud, hud_y, rm_w, hud_h});
                if (rx_hud > vx + 4.0f * sc &&
                    uictx.button_at(rx_hud, hud_y, rm_w, hud_h, rm_lbl,
                                    !render_controls.nextgen_pt && (render_controls.path_tracing || render_controls.ray_tracing),
                                    render_controls.path_tracing ? theme.domain_render : col_accent, 11.5f,
                                    "Click to cycle Raster -> Hybrid RT -> Pure RT -> Path Tracing (F6 / F10)",
                                    0x5101u)) {
                    switch (render_mode_of(render_controls)) {
                    case RenderMode::Raster:      set_render_mode(render_controls, RenderMode::HybridRT); break;
                    case RenderMode::HybridRT:    set_render_mode(render_controls, RenderMode::PureRT); break;
                    case RenderMode::PureRT:
                        set_render_mode(render_controls, RenderMode::PathTracing);
                        if (!world.path_tracing_ready()) {
                            toast("Path Tracing PSOs compiling in background - Hybrid RT stays live until ready");
                        }
                        break;
                    case RenderMode::PathTracing:
                    case RenderMode::NextGenPT:   set_render_mode(render_controls, RenderMode::Raster); break;
                    }
                }
                const bool ng_has_spp = render_controls.nextgen_pt && (render_controls.nextgen_furnace || !render_controls.pt_denoise);
                const std::string ng_lbl = render_controls.nextgen_pt
                    ? (render_controls.nextgen_furnace
                           ? (compact_hud ? std::format("NG Furn ({})", render_controls.nextgen_spp_display)
                                          : std::format("NextGen Furnace ({})", render_controls.nextgen_spp_display))
                           : (render_controls.pt_denoise
                                  ? (render_controls.nextgen_dlss_rr_active
                                         ? (compact_hud ? "NG RR" : "NextGen DLSS-RR")
                                         : (compact_hud ? "NG SVGF" : "NextGen SVGF"))
                                  : (compact_hud ? std::format("NG ({})", render_controls.nextgen_spp_display)
                                                 : std::format("NextGen ({} SPP)", render_controls.nextgen_spp_display))))
                    : (compact_hud ? "NextGen" : "NextGen PT");
                const std::string_view ng_width_ref = ng_has_spp
                    ? (compact_hud
                           ? (render_controls.nextgen_furnace ? std::string_view("NG Furn (9999)") : std::string_view("NG (9999)"))
                           : (render_controls.nextgen_furnace ? std::string_view("NextGen Furnace (9999)") : std::string_view("NextGen (9999 SPP)")))
                    : std::string_view(ng_lbl);
                const f32 ng_w = std::max((compact_hud ? 64.0f : 86.0f) * sc,
                    std::max(ui.measure_text(ng_lbl, 11.5f * sc), ui.measure_text(ng_width_ref, 11.5f * sc)) + 16.0f * sc);
                const f32 ng_x = rx_hud - ng_w - 6.0f * sc;
                if (ng_x > vx + 4.0f * sc &&
                    uictx.button_at(ng_x, hud_y, ng_w, hud_h, ng_lbl, render_controls.nextgen_pt,
                                    theme.domain_physics, 11.5f,
                                    "Toggle Standalone NextGenRenderer Path Tracer [Ctrl+F10] (Shift+F10: Real-Time Denoiser / Unbiased Reference)",
                                    0x5102u)) {
                    render_controls.nextgen_pt = !render_controls.nextgen_pt;
                    if (render_controls.nextgen_pt) {
                        render_controls.path_tracing = false;
                        render_controls.rt_debug_view = 0u;
                    }
                    toast(render_controls.nextgen_pt
                              ? (render_controls.pt_denoise
                                     ? (render_controls.nextgen_dlss_rr && world.dlss_supported()
                                            ? "NextGenRenderer ACTIVE (DLSS-RR Neural | Shift+F10: Reference)"
                                            : "NextGenRenderer ACTIVE (Real-Time SVGF | Shift+F10: Reference)")
                                     : "NextGenRenderer ACTIVE (Unbiased Reference PT | Shift+F10: Real-Time)")
                              : "Returned to NOVA WorldRenderer");
                }
                const bool sv_active = render_controls.nextgen_pt && render_controls.nextgen_smart_vol;
                const std::string sv_lbl = sv_active
                    ? std::format("Vol PT {:.0f}m", render_controls.nextgen_smart_vol_radius)
                    : "Vol PT";
                const f32 sv_w = std::max(64.0f * sc, ui.measure_text(sv_lbl, 11.5f * sc) + 16.0f * sc);
                const f32 sv_x = ng_x - sv_w - 6.0f * sc;
                if (sv_x > vx + 4.0f * sc &&
                    uictx.button_at(sv_x, hud_y, sv_w, hud_h, sv_lbl, sv_active,
                                    Vec4{0.15f, 0.85f, 0.96f, 1.0f}, 11.5f,
                                    "Smart Volume PT: Full-quality Path Tracing inside focus volume (default 10m / 120 deg), low-cost fast shading outside",
                                    0x5103u)) {
                    if (!render_controls.nextgen_pt) {
                        render_controls.nextgen_pt = true;
                        render_controls.path_tracing = false;
                        render_controls.rt_debug_view = 0u;
                        render_controls.nextgen_smart_vol = true;
                    } else {
                        render_controls.nextgen_smart_vol = !render_controls.nextgen_smart_vol;
                    }
                    toast(render_controls.nextgen_smart_vol
                              ? std::format("Smart Volume PT ON ({:.0f}m / {:.0f} deg {})",
                                            render_controls.nextgen_smart_vol_radius,
                                            render_controls.nextgen_smart_vol_cone,
                                            render_controls.nextgen_smart_vol_mode == 1u ? "Actor" : "Camera Cone")
                              : "Smart Volume PT OFF (Full-Scene PT)");
                }
            }

            // C2. Bottom-Left Live 3D RGB Orientation Axis Gizmo (anchored to active 3D Perspective pane!)
            if (show_axis_gizmo) {
                const f32 ax_sz = 62.0f * sc;
                const bool use_main_vp = (main_viewport_rect.z > 80.0f && main_viewport_rect.w > 80.0f);
                const f32 ax_x = (use_main_vp ? main_viewport_rect.x : vp_x0) + 12.0f * sc;
                const f32 ax_y = (use_main_vp ? (main_viewport_rect.y + main_viewport_rect.w) : vp_y1) - ax_sz - 12.0f * sc;
                ui.rect_rounded(ax_x, ax_y, ax_sz, ax_sz, 8.0f * sc,
                                renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.78f), Vec4{0.3137f, 0.4314f, 0.6275f, 0.45f}, 1.0f * sc);
                const f32 ocx = ax_x + ax_sz * 0.5f;
                const f32 ocy = ax_y + ax_sz * 0.52f;
                const f32 alen = 20.0f * sc;
                const Vec3 cf = math::normalize(cam.target - cam.position);
                const Vec3 cr = math::normalize(math::cross(cf, cam.up));
                const Vec3 cu = math::cross(cr, cf);
                auto draw_axis = [&](const Vec3& dir, const Vec4& c, const char* lbl) {
                    const f32 sx = math::dot(dir, cr) * alen;
                    const f32 sy = -math::dot(dir, cu) * alen;
                    ui.line(ocx, ocy, ocx + sx, ocy + sy, 2.0f * sc, c);
                    ui.text(ocx + sx * 1.18f - 3.5f * sc, ocy + sy * 1.18f - 5.5f * sc, lbl, 10.0f * sc, c);
                };
                draw_axis({1, 0, 0}, Vec4{1.000f, 0.302f, 0.302f, 1.0f}, "X"); // #ff4d4d
                draw_axis({0, 0, 1}, Vec4{0.490f, 0.851f, 0.341f, 1.0f}, "Y"); // depth  (Z-up display)
                draw_axis({0, 1, 0}, Vec4{0.302f, 0.608f, 1.000f, 1.0f}, "Z"); // up
                ui.circle_filled(ocx, ocy, 2.5f * sc, col_text, 10);
            }
            if (main_viewport_rect.z > 64.0f && main_viewport_rect.w > 64.0f) {
                draw_cutscene_viewport_overlay(ui, main_viewport_rect.x, main_viewport_rect.y,
                                               main_viewport_rect.z, main_viewport_rect.w, sc);
            }

            // D. Left Vertical Viewport Tool Panel (MODEL Mode: Smart Blender Left Tool Shelf!)
            if (mesh_edit.active) {
                const f32 shelf_w = 112.0f * sc;
                const f32 shelf_y = hud_y + hud_h + 10.0f * sc;
                const f32 shelf_h = 490.0f * sc;
                ui.rect_shadow(vp_x0, shelf_y + 2.0f * sc, shelf_w, shelf_h, theme.radius_lg * sc, 14.0f * sc, renderer::ui_alpha(theme.shadow, 0.42f));
                ui.rect_rounded(vp_x0, shelf_y, shelf_w, shelf_h, theme.radius_lg * sc, renderer::ui_alpha(col_panel, 0.95f), col_border, 1.0f * sc);
                ui.rect(vp_x0 + 8.0f * sc, shelf_y + 1.0f * sc, shelf_w - 16.0f * sc, 2.0f * sc, col_model_accent);

                const f32 sx = vp_x0 + 6.0f * sc;
                const f32 sw_i = shelf_w - 12.0f * sc;
                const f32 sg = 4.0f * sc;
                f32 sy = shelf_y + 8.0f * sc;

                // 1. Compact Vertex / Edge / Face Selector (1 | 2 | 3)
                const f32 s3 = (sw_i - sg * 2.0f) / 3.0f;
                if (uictx.button_at(sx,               sy, s3, 22.0f * sc, "1 V", mesh_edit.select_mode == MeshSelectMode::Vertex, col_model_accent, 10.2f, "Vertex Select [1]")) {
                    mesh_edit.select_mode = MeshSelectMode::Vertex; mesh_edit.op_mode = MeshOpMode::None;
                }
                if (uictx.button_at(sx + s3 + sg,     sy, s3, 22.0f * sc, "2 E", mesh_edit.select_mode == MeshSelectMode::Edge,   col_model_accent, 10.2f, "Edge Select [2] (Alt+Click = Edge Loop)")) {
                    mesh_edit.select_mode = MeshSelectMode::Edge;   mesh_edit.op_mode = MeshOpMode::None;
                }
                if (uictx.button_at(sx + (s3+sg)*2.f, sy, s3, 22.0f * sc, "3 F", mesh_edit.select_mode == MeshSelectMode::Face,   col_model_accent, 10.2f, "Face Select [3]")) {
                    mesh_edit.select_mode = MeshSelectMode::Face;   mesh_edit.op_mode = MeshOpMode::None;
                }
                sy += 27.0f * sc;
                ui.rect(sx, sy, sw_i, 1.0f * sc, col_border);
                sy += 5.0f * sc;

                // 2. Transform Modal Tools (G Move | R Rotate | S Scale)
                const f32 th_b = 24.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Move       [G]", mesh_edit.op_mode == MeshOpMode::GrabDrag, col_accent, 10.2f, "Grab/Move Selection [G] + X/Y/Z Axis Lock")) {
                    mesh_edit.req_modal_grab = true;
                }
                sy += th_b + 3.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Rotate     [R]", mesh_edit.op_mode == MeshOpMode::RotateDrag, theme.domain_camera, 10.2f, "Rotate Selection [R] + X/Y/Z Axis Lock")) {
                    mesh_edit.req_modal_rotate = true;
                }
                sy += th_b + 3.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Scale      [S]", mesh_edit.op_mode == MeshOpMode::ScaleDrag, col_amber, 10.2f, "Scale Selection [S] + X/Y/Z Axis Lock")) {
                    mesh_edit.req_modal_scale = true;
                }
                sy += th_b + 6.0f * sc;
                ui.rect(sx, sy, sw_i, 1.0f * sc, col_border);
                sy += 5.0f * sc;

                // 3. Blender Mesh Modeling Tools (E | Alt+E | I | Ctrl+B | Ctrl+R | Subdiv | Shift+D)
                if (uictx.button_at(sx, sy, sw_i, th_b, "Extrude    [E]", mesh_edit.op_mode == MeshOpMode::ExtrudeDrag, col_model_accent, 10.2f, "Extrude Region [E] — drag mouse live")) {
                    mesh_edit.req_modal_extrude = true;
                }
                sy += th_b + 3.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Extrude..[A+E]", mesh_edit.op_mode == MeshOpMode::ExtrudeMenu, col_model_accent, 10.0f, "Extrude Menu [Alt+E]: Region / Along Normals / Individual")) {
                    mesh_edit.extrude_menu_pos = {vp_x0 + shelf_w + 8.0f * sc, sy};
                    mesh_edit.op_mode = MeshOpMode::ExtrudeMenu;
                }
                sy += th_b + 3.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Inset      [I]", mesh_edit.op_mode == MeshOpMode::InsetDrag, col_model_accent, 10.2f, "Inset Face [I] — drag Width, Scroll Depth")) {
                    mesh_edit.req_modal_inset = true;
                }
                sy += th_b + 3.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Bevel    [C+B]", mesh_edit.op_mode == MeshOpMode::BevelDrag, col_amber, 10.2f, "Bevel Edges [Ctrl+B] — drag Width, Scroll Segs (1..6)")) {
                    mesh_edit.req_modal_bevel = true;
                }
                sy += th_b + 3.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Loop Cut [C+R]", mesh_edit.op_mode == MeshOpMode::LoopCut, col_amber, 10.0f, "Loop Cut [Ctrl+R] — hover edge, Scroll cuts, LMB slice")) {
                    mesh_edit.op_mode = (mesh_edit.op_mode == MeshOpMode::LoopCut) ? MeshOpMode::None : MeshOpMode::LoopCut;
                }
                sy += th_b + 3.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Subdivide", false, col_green, 10.2f, "Subdivide selected faces (or entire mesh)")) {
                    apply_mesh_subdivide(world);
                }
                sy += th_b + 3.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Dup      [S+D]", false, col_green, 10.2f, "Duplicate Faces [Shift+D] + Grab")) {
                    mesh_edit.req_modal_duplicate = true;
                }
                sy += th_b + 3.0f * sc;
                if (uictx.button_at(sx, sy, sw_i, th_b, "Retopo  [S+R]", false, col_green, 10.0f, "Smart Retopology — rebuild clean quads with UVs & sharp edges")) {
                    apply_mesh_retopo(world);
                }
                sy += th_b + 6.0f * sc;
                ui.rect(sx, sy, sw_i, 1.0f * sc, col_border);
                sy += 5.0f * sc;

                // 4. Compact Bottom Utility Pairs (Fill/Del | Snap/Undo)
                const f32 s2 = (sw_i - sg) * 0.5f;
                if (uictx.button_at(sx,           sy, s2, 22.0f * sc, "Fill", false, col_green, 10.0f, "Fill Face [F]")) apply_mesh_fill(world);
                if (uictx.button_at(sx + s2 + sg, sy, s2, 22.0f * sc, "Del",  false, {0.90f, 0.28f, 0.30f, 1.0f}, 10.0f, "Delete Faces [X]")) apply_mesh_delete(world);
                sy += 25.0f * sc;
                if (uictx.button_at(sx,           sy, s2, 22.0f * sc, "Snap", snap_enabled, col_amber, 10.0f, "Toggle Grid Snap")) snap_enabled = !snap_enabled;
                if (uictx.button_at(sx + s2 + sg, sy, s2, 22.0f * sc, "Undo", !mesh_edit.undo_stack.empty(), col_card_hi, 10.0f, "Mesh Undo [Ctrl+Z]")) (void)mesh_undo(world);
            }
        }

        // ============================================================ LEFT PANEL: NOVA STUDIO 1.0 SCENE HIERARCHY (EXACT #0e1624)
        auto clip_name = [](std::string_view s, usize max_chars) -> std::string {
            if (s.size() <= max_chars) return std::string(s);
            return std::string(s.substr(0, max_chars - 2)) + "..";
        };
        const f32 lx = nav_rail_w + gap;
        const f32 ly = top_h + gap;
        const f32 lh = std::max(140.0f * sc, H - status_h - ly - cb_h - gap * 2.0f);
        if (left_panel_open && !viewport_maximized) {
        ui.rect_rounded(lx, ly, left_w, lh, theme.radius_lg * sc, col_panel, col_border, 1.0f * sc);

        // Panel Header Tab Bar (34px): [Scene Hierarchy] + [+] Quick-Add button + compact Tasks tab
        const f32 htab_h = 34.0f * sc;
        ui.rect(lx + 1.0f * sc, ly + htab_h - 1.0f * sc, left_w - 2.0f * sc, 1.0f * sc, col_border);
        {
            const f32 ty0 = ly + 4.0f * sc;
            const f32 th0 = 26.0f * sc;
            const bool sc_act = (left_tab == LeftTab::Scene);
            const f32 sw_t = 148.0f * sc;
            const bool hov_sc = !panel_input_blocked && (mx >= lx + 8.0f * sc && mx <= lx + 8.0f * sc + sw_t && my >= ty0 && my <= ty0 + th0);
            if (sc_act) ui.rect_rounded(lx + 8.0f * sc, ty0, sw_t, th0, 7.0f * sc, col_selected);
            else if (hov_sc) ui.rect_rounded(lx + 8.0f * sc, ty0, sw_t, th0, 7.0f * sc, col_card);
            ui.icon(renderer::UiIcon::Scene, lx + 20.0f * sc, ty0 + th0 * 0.5f, 13.5f * sc, sc_act ? col_text : col_muted);
            ui.text(lx + 32.0f * sc, uictx.text_y(ty0, th0, 13.0f * sc), "Scene Hierarchy", 13.0f * sc, sc_act ? col_text : col_muted);
            if (hov_sc && lmb_press) left_tab = LeftTab::Scene;

            const usize n_tasks = active_task_count();
            const std::string t_lbl = n_tasks > 0 ? std::format("Tasks({})", n_tasks) : "Tasks";
            const f32 tx0 = lx + 160.0f * sc;
            const f32 tw_t = 62.0f * sc;
            const bool tk_act = (left_tab == LeftTab::Tasks);
            const bool hov_tk = !panel_input_blocked && (mx >= tx0 && mx <= tx0 + tw_t && my >= ty0 && my <= ty0 + th0);
            if (tk_act) ui.rect_rounded(tx0, ty0, tw_t, th0, 7.0f * sc, col_selected);
            else if (hov_tk) ui.rect_rounded(tx0, ty0, tw_t, th0, 7.0f * sc, col_card);
            ui.text(tx0 + 8.0f * sc, uictx.text_y(ty0, th0, 12.0f * sc), t_lbl, 12.0f * sc,
                    tk_act ? col_text : (n_tasks > 0 ? col_green : col_muted));
            if (hov_tk && lmb_press) left_tab = LeftTab::Tasks;

            // Right-aligned white [+] Quick-Add Entity Popover button!
            const f32 px_b = lx + left_w - 30.0f * sc;
            const bool hov_add = !panel_input_blocked && (mx >= px_b && mx <= px_b + 24.0f * sc && my >= ty0 + 1.0f * sc && my <= ty0 + th0 - 1.0f * sc);
            if (hov_add || show_add_menu_) {
                ui.rect_rounded(px_b, ty0 + 1.0f * sc, 24.0f * sc, th0 - 2.0f * sc, 6.0f * sc, show_add_menu_ ? col_accent : col_card);
                uictx.set_tooltip("Add Actor / Object / Light / FX to Scene");
            }
            ui.icon(renderer::UiIcon::Plus, px_b + 12.0f * sc, ty0 + th0 * 0.5f, 14.0f * sc, col_ink);
            if (hov_add && lmb_press) {
                show_add_menu_ = !show_add_menu_;
                add_menu_opened_this_frame_ = show_add_menu_;
                add_menu_pos_ = {lx + left_w + 4.0f * sc, ly + htab_h};
            }
        }

        const f32 lpad = 8.0f * sc;
        const f32 inner_lw = left_w - lpad * 2.0f;
        f32 cy = ly + htab_h + 7.0f * sc;
        const f32 content_top = cy;
        const f32 content_bot = ly + lh - 8.0f * sc;

        if (left_tab == LeftTab::Scene || left_tab == LeftTab::Files) {
            // Real live Search box matching nova-studio.html ("Search in scene...")
            if (uictx.text_input_box(9101u, lx + lpad, cy, inner_lw, 28.0f * sc, hier_search_,
                                     "Search in scene...", input, focused_text_id, true, nullptr, ui_time_sec_)) {
                left_scroll_[0] = 0.0f;
            }
            cy += 33.0f * sc;

            // Compact visibility filter strip: ALL | VIS | HID | SOLO
            int hidden_count = 0;
            for (const auto& e : entities) {
                if (!e.visible) ++hidden_count;
            }
            const f32 fp_w = (inner_lw - 12.0f * sc) / 4.0f;
            const f32 fp_h = 21.0f * sc;
            if (btn(lx + lpad,                    cy, fp_w, fp_h, std::format("ALL {}", entities.size()), outliner_filter == OutlinerFilter::All, col_accent, 10.0f)) { outliner_filter = OutlinerFilter::All; left_scroll_[0] = 0.0f; }
            if (btn(lx + lpad + (fp_w + 4*sc),    cy, fp_w, fp_h, "VIS",  outliner_filter == OutlinerFilter::Visible, col_green, 10.0f)) { outliner_filter = OutlinerFilter::Visible; left_scroll_[0] = 0.0f; }
            if (btn(lx + lpad + (fp_w + 4*sc)*2,  cy, fp_w, fp_h, "HID",  outliner_filter == OutlinerFilter::Hidden, col_danger, 10.0f)) { outliner_filter = OutlinerFilter::Hidden; left_scroll_[0] = 0.0f; }
            if (btn(lx + lpad + (fp_w + 4*sc)*3,  cy, fp_w, fp_h, solo_active_ ? "ALL" : "SOLO", solo_active_, col_amber, 10.0f)) solo_selected(world);
            cy += fp_h + 6.0f * sc;

            std::string hier_q = hier_search_;
            for (char& c : hier_q) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

            const f32 list_top = cy;
            f32 row_y = list_top - left_scroll_[0];
            const f32 row_h = 27.0f * sc;
            ui.push_clip(lx + 2.0f * sc, list_top, left_w - 4.0f * sc, std::max(8.0f * sc, content_bot - list_top));

            // Collapsible Level Root Row ("Level_01" / active project name)
            {
                const std::string lvl_name = project_active ? current_project_name : "Level_01";
                if (row_y >= list_top - row_h && row_y <= content_bot) {
                    const f32 rx = lx + lpad, rw = inner_lw;
                    const bool hov = !panel_input_blocked && (mx >= rx && mx <= rx + rw && my >= row_y && my <= row_y + row_h);
                    if (hov) ui.rect_rounded(rx, row_y, rw, row_h - 1.0f * sc, 6.0f * sc, col_card_hi);
                    ui.icon(hier_root_open_ ? renderer::UiIcon::ChevronDown : renderer::UiIcon::ChevronRight,
                            rx + 9.0f * sc, row_y + row_h * 0.5f, 10.0f * sc, col_muted);
                    ui.icon(renderer::UiIcon::Scene, rx + 24.0f * sc, row_y + row_h * 0.5f, 13.0f * sc, col_text);
                    ui.text(rx + 36.0f * sc, uictx.text_y(row_y, row_h, 12.5f * sc), lvl_name, 12.5f * sc, col_text);
                    if (hov && lmb_press) hier_root_open_ = !hier_root_open_;
                }
                row_y += row_h;
            }

            if (hier_root_open_) {
                auto entity_category = [](const CraftEntity& e) -> int {
                    switch (e.kind) {
                        case EntityKind::PointLight:
                            return 1; // Lighting
                        case EntityKind::CineCamera:
                        case EntityKind::PlayerPawn:
                            return 2; // Cameras & Actors
                        case EntityKind::Water:
                        case EntityKind::Cloth:
                        case EntityKind::DestructibleWall:
                            return 3; // FX & Simulation
                        case EntityKind::Mesh:
                        case EntityKind::Plane:
                        case EntityKind::Terrain:
                        default:
                            return 0; // Environment
                    }
                };

                const bool match_sky = (outliner_filter != OutlinerFilter::Hidden) &&
                                       (hier_q.empty() || std::string("sky & sun atmosphere directional light").find(hier_q) != std::string::npos);
                const bool match_cam = (outliner_filter != OutlinerFilter::Hidden) &&
                                       (hier_q.empty() || std::string("camera system lens imax cinema").find(hier_q) != std::string::npos);

                std::array<std::vector<usize>, 4> cat_items{};
                std::vector<u8> hier_listed(entities.size(), 0u);
                for (usize i = 0; i < entities.size(); ++i) {
                    const auto& e = entities[i];
                    if (outliner_filter == OutlinerFilter::Visible && !e.visible) continue;
                    if (outliner_filter == OutlinerFilter::Hidden && e.visible && e.vgeo_slice_mask == ~0ull) continue;
                    if (!hier_q.empty()) {
                        std::string el = e.name;
                        for (char& c : el) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        if (el.find(hier_q) == std::string::npos) continue;
                    }
                    hier_listed[i] = 1u;
                }
                // Hierarchy (step 3.4): a child is listed right under its parent, in the parent's category, indented.
                // A child whose parent is filtered out of the list is shown as a root.
                std::vector<int> hier_row_depth(entities.size(), 0);
                {
                    std::vector<std::vector<usize>> kids(entities.size());
                    std::vector<usize> roots;
                    for (usize i = 0; i < entities.size(); ++i) {
                        if (!hier_listed[i]) continue;
                        const int p = entities[i].parent_guid ? find_entity_by_guid(entities[i].parent_guid) : -1;
                        if (p >= 0 && p != static_cast<int>(i) && hier_listed[static_cast<usize>(p)]) kids[static_cast<usize>(p)].push_back(i);
                        else roots.push_back(i);
                    }
                    std::vector<u8> emitted(entities.size(), 0u);
                    for (const usize r : roots) {
                        auto& bucket = cat_items[static_cast<usize>(entity_category(entities[r]))];
                        std::vector<std::pair<usize, int>> stack{{r, 0}};
                        while (!stack.empty()) {
                            const auto [cur, d] = stack.back();
                            stack.pop_back();
                            if (emitted[cur]) continue;
                            emitted[cur] = 1u;
                            bucket.push_back(cur);
                            hier_row_depth[cur] = d;
                            for (auto it = kids[cur].rbegin(); it != kids[cur].rend(); ++it) stack.push_back({*it, d + 1});
                        }
                    }
                }

                struct HierCategoryMeta {
                    const char* label;
                    Vec4 color;
                    bool has_builtin;
                };
                const std::array<HierCategoryMeta, 4> cat_meta = {{
                    {"Environment",      col_green,           false},
                    {"Lighting",         col_amber,           match_sky},
                    {"Cameras & Actors", theme.domain_camera, match_cam},
                    {"FX & Simulation",  col_accent,          false},
                }};

                outliner_drag_over_row_ = false;
                if (outliner_drag_src_ >= 0 && lmb_down && !outliner_drag_live_) {
                    const f32 ddx = mx - outliner_drag_start_.x, ddy = my - outliner_drag_start_.y;
                    if (ddx * ddx + ddy * ddy > 36.0f * sc * sc) outliner_drag_live_ = true;
                }
                for (usize ci = 0; ci < 4u; ++ci) {
                    const usize total_in_cat = cat_items[ci].size() + (cat_meta[ci].has_builtin ? 1u : 0u);
                    if (total_in_cat == 0u) continue;

                    // Collapsible Category Folder Row
                    const bool cat_open = !hier_q.empty() || hier_cat_open_[ci];
                    const f32 cat_h = 24.0f * sc;
                    if (row_y >= list_top - cat_h && row_y <= content_bot) {
                        const f32 rx = lx + lpad + 8.0f * sc;
                        const f32 rw = inner_lw - 8.0f * sc;
                        const bool hov = !panel_input_blocked && (mx >= rx && mx <= rx + rw && my >= row_y && my <= row_y + cat_h - 1.0f * sc);
                        if (hov) {
                ui.rect_rounded(rx, row_y, rw, cat_h - 1.0f * sc, 5.0f * sc, renderer::ui_alpha(col_card_hi, 0.85f));
                        }
                        ui.icon(cat_open ? renderer::UiIcon::ChevronDown : renderer::UiIcon::ChevronRight,
                                rx + 7.0f * sc, row_y + cat_h * 0.5f, 9.5f * sc, col_muted);
                        ui.icon(renderer::UiIcon::Folder, rx + 21.0f * sc, row_y + cat_h * 0.5f, 12.0f * sc, cat_meta[ci].color);
                        ui.text(rx + 33.0f * sc, uictx.text_y(row_y, cat_h, 11.8f * sc), cat_meta[ci].label, 11.8f * sc, col_text);

                        const std::string cnt = std::format("{}", total_in_cat);
                        const f32 cw = std::max(18.0f * sc, ui.measure_text(cnt, 10.0f * sc) + 8.0f * sc);
                        const f32 cx_b = rx + rw - cw - 3.0f * sc;
                        ui.rect_rounded(cx_b, row_y + 4.0f * sc, cw, cat_h - 9.0f * sc, 4.0f * sc, col_well);
                        ui.text(cx_b + (cw - ui.measure_text(cnt, 10.0f * sc)) * 0.5f,
                                uictx.text_y(row_y, cat_h, 10.0f * sc), cnt, 10.0f * sc, col_muted);

                        if (hov && lmb_press && hier_q.empty()) {
                            hier_cat_open_[ci] = !hier_cat_open_[ci];
                        }
                    }
                    row_y += cat_h;

                    if (!cat_open) continue;

                    // Built-in Scene Systems inside their respective categories
                    if (ci == 1u && match_sky) {
                        if (row_y >= list_top - row_h && row_y <= content_bot) {
                            const f32 rx = lx + lpad + 14.0f * sc, rw = inner_lw - 14.0f * sc;
                            const bool hov = !panel_input_blocked && (mx >= rx && mx <= rx + rw && my >= row_y && my <= row_y + row_h - 1 * sc);
                            ui.rect_rounded(rx, row_y, rw, row_h - 1 * sc, 6 * sc,
                        inspect_sky ? col_selected : (hov ? col_card_hi : Vec4{0, 0, 0, 0}),
                        inspect_sky ? col_border_hi : Vec4{0, 0, 0, 0}, 1.0f * sc);
                            ui.icon(renderer::UiIcon::Sun, rx + 14 * sc, row_y + row_h * 0.5f, 13.0f * sc, col_amber);
                            ui.text(rx + 28 * sc, uictx.text_y(row_y, row_h, 12.0f * sc), "Directional Light & Sky", 12.0f * sc, inspect_sky ? col_text : col_muted);
                            if (hov && lmb_press) { clear_multi_select(); sync_tab(InspectorTab::Lighting); }
                        }
                        row_y += row_h;
                    }
                    if (ci == 2u && match_cam) {
                        if (row_y >= list_top - row_h && row_y <= content_bot) {
                            const f32 rx = lx + lpad + 14.0f * sc, rw = inner_lw - 14.0f * sc;
                            const bool hov = !panel_input_blocked && (mx >= rx && mx <= rx + rw && my >= row_y && my <= row_y + row_h - 1 * sc);
                            ui.rect_rounded(rx, row_y, rw, row_h - 1 * sc, 6 * sc,
                        inspect_camera ? col_selected : (hov ? col_card_hi : Vec4{0, 0, 0, 0}),
                        inspect_camera ? col_border_hi : Vec4{0, 0, 0, 0}, 1.0f * sc);
                            ui.icon(renderer::UiIcon::Camera, rx + 14 * sc, row_y + row_h * 0.5f, 13.0f * sc, theme.domain_camera);
                            const std::string cam_row_lbl = std::format("Cinema Camera ({:.0f}mm)", camera_rig.focal_length_mm);
                            ui.text(rx + 28 * sc, uictx.text_y(row_y, row_h, 12.0f * sc), cam_row_lbl, 12.0f * sc, inspect_camera ? col_text : col_muted);
                            if (hov && lmb_press) { clear_multi_select(); sync_tab(InspectorTab::Camera); }
                        }
                        row_y += row_h;
                    }

                    // Entities + Expandable VGEO Material Layers (with Ctrl+Click Multi-Select!)
                    for (const usize i : cat_items[ci]) {
                        auto& e = entities[i];
                        const bool has_layers = e.vgeo.valid() && e.vgeo_layer_names.size() > 1;
                        if (row_y >= list_top - 2 * sc && row_y + row_h <= content_bot) {
                            const bool is_sel = (!inspect_sky && !inspect_camera && is_entity_selected(static_cast<int>(i)));
                            const bool is_primary = (!inspect_sky && !inspect_camera && static_cast<int>(i) == selected);
                            const f32 hier_ind = static_cast<f32>(std::min(hier_row_depth[i], 6)) * 12.0f * sc;
                            const f32 rx = lx + lpad + 14.0f * sc + hier_ind, rw = inner_lw - 14.0f * sc - hier_ind, rh = row_h - 3 * sc;
                            const f32 btn_sz = 18 * sc;
                            const f32 b_focus_x = rx + rw - btn_sz - 3 * sc;
                            const f32 b_lock_x  = b_focus_x - btn_sz - 2 * sc;
                            const f32 b_col_x   = b_lock_x - 18 * sc - 2 * sc;
                            const f32 b_vis_x   = b_col_x - 20 * sc - 2 * sc;
                            const f32 b_exp_x   = rx + 4 * sc;

                            const bool hov_row = !panel_input_blocked && (mx >= rx && mx <= rx + rw && my >= row_y && my <= row_y + rh);
                            const bool hov_exp = !panel_input_blocked && has_layers && (mx >= b_exp_x && mx <= b_exp_x + 18 * sc && my >= row_y && my <= row_y + rh);
                            const bool hov_vis = !panel_input_blocked && (mx >= b_vis_x && mx <= b_vis_x + 20 * sc && my >= row_y + 2 * sc && my <= row_y + rh - 2 * sc);
                            const bool hov_col = !panel_input_blocked && (mx >= b_col_x && mx <= b_col_x + 18 * sc && my >= row_y + 2 * sc && my <= row_y + rh - 2 * sc);
                            const bool hov_lck = !panel_input_blocked && (mx >= b_lock_x && mx <= b_lock_x + btn_sz && my >= row_y + 2 * sc && my <= row_y + rh - 2 * sc);
                            const bool hov_foc = !panel_input_blocked && (mx >= b_focus_x && mx <= b_focus_x + btn_sz && my >= row_y + 2 * sc && my <= row_y + rh - 2 * sc);

                            ui.rect_rounded(rx, row_y, rw, rh, 6 * sc,
                                            is_primary ? renderer::ui_tint(col_selected, col_accent, 0.32f)
                                                       : (is_sel ? renderer::ui_alpha(col_selected, 0.82f)
                                                                 : (hov_row ? col_card_hi : Vec4{0.0f, 0.0f, 0.0f, 0.0f})),
                                            is_primary ? col_accent : (is_sel ? renderer::ui_alpha(col_accent, 0.65f) : Vec4{0, 0, 0, 0}),
                                            1.2f * sc);

                            // Drag-to-parent drop target (step 3.4b)
                            const bool drop_tgt = outliner_drag_live_ && hov_row && outliner_drag_src_ >= 0 &&
                                                  outliner_drag_src_ != static_cast<int>(i);
                            if (outliner_drag_live_ && hov_row) outliner_drag_over_row_ = true;
                            if (drop_tgt) {
                                ui.rect_outline(rx, row_y, rw, rh, 2.0f * sc, col_green);
                                if (lmb_rel) {
                                    const int src = outliner_drag_src_;
                                    outliner_drag_src_ = -1;
                                    outliner_drag_live_ = false;
                                    if (set_entity_parent(src, static_cast<int>(i)))
                                        toast(std::format("Parented {} to {}", entities[static_cast<usize>(src)].name, e.name));
                                }
                            }

                            f32 name_x = rx + 20 * sc;
                            if (has_layers) {
                                ui.rect_rounded(b_exp_x, row_y + 4 * sc, 17 * sc, rh - 8 * sc, 4 * sc,
                                                hov_exp ? col_accent : col_card_hi);
                                ui.text(b_exp_x + 4.5f * sc, row_y + 4.5f * sc, e.expanded ? "-" : "+", 12.5f * sc,
                                        hov_exp ? col_ink : col_text);
                                name_x = rx + 34 * sc;
                            }
                            Vec4 dot = col_green;
                            if (e.vgeo.valid()) dot = col_accent;
                            else if (e.kind == EntityKind::PointLight) dot = {1.0f, 0.85f, 0.25f, 1.0f};
                            else if (e.kind == EntityKind::Terrain) dot = {0.35f, 0.88f, 0.55f, 1.0f};
                            else if (e.kind == EntityKind::CineCamera) dot = theme.domain_camera;
                            else if (e.kind == EntityKind::PlayerPawn) dot = {0.55f, 0.78f, 1.0f, 1.0f};
                            else if (e.kind == EntityKind::GridBox) dot = {0.96f, 0.46f, 0.10f, 1.0f};
                        else if (e.kind == EntityKind::Water || e.kind == EntityKind::Cloth || e.kind == EntityKind::DestructibleWall) dot = col_accent;
                            else if (e.is_static_village) dot = col_amber;
                            if (!e.visible) dot = col_disabled;
                            ui.circle_filled(name_x - 9 * sc, row_y + rh * 0.5f, 3.6f * sc, dot);

                            // Clean AAA Outliner: show inline icons on Hover (or always show EyeOff / Lock when active) -> full readable names!
                            const bool show_vis_pill = hov_row || !e.visible;
                            const bool show_col_pill = hov_row;
                            const bool show_lck_pill = hov_row || e.locked;
                            const bool show_foc_pill = hov_row;
                            const f32 name_right = hov_row ? (b_vis_x - 4.0f * sc)
                                                 : (!e.visible ? (b_vis_x - 4.0f * sc)
                                                 : (e.locked   ? (b_lock_x - 4.0f * sc)
                                                               : (rx + rw - 6.0f * sc)));
                            ui.text(name_x, row_y + 5 * sc,
                                    renderer::ui_fit_label(ui, e.name, 11.2f * sc, std::max(36.0f * sc, name_right - name_x)),
                                    11.2f * sc, e.visible ? (is_sel ? col_text : col_muted) : col_disabled);

                            // Inline [Eye] Hide-Show compact icon pill
                            if (show_vis_pill) {
                                ui.rect_rounded(b_vis_x, row_y + 3 * sc, 20 * sc, rh - 6 * sc, 4 * sc,
                                                e.visible ? (hov_vis ? col_green : renderer::ui_tint(col_card, col_green, 0.18f))
                                                          : (hov_vis ? col_danger : renderer::ui_tint(col_card, col_danger, 0.18f)));
                                ui.icon(e.visible ? renderer::UiIcon::Eye : renderer::UiIcon::EyeOff,
                                        b_vis_x + 10 * sc, row_y + rh * 0.5f, 11.5f * sc,
                                        hov_vis ? col_ink : (e.visible ? col_green : col_danger));
                            }

                            // Inline [C] Player Collision Active/Inactive compact pill (hover-only)
                            if (show_col_pill) {
                                const bool col_eff = render_controls.player_collision && e.has_collider &&
                                                     (e.visible || render_controls.collide_when_hidden);
                                ui.rect_rounded(b_col_x, row_y + 3 * sc, 18 * sc, rh - 6 * sc, 4 * sc,
                                                col_eff ? (hov_col ? col_accent : renderer::ui_tint(col_card, col_accent, 0.22f))
                                                        : (hov_col ? col_card_hi : col_card));
                                ui.text(b_col_x + 5.0f * sc, row_y + 5 * sc, e.has_collider ? "C" : "-", 10.0f * sc,
                                        col_eff ? (hov_col ? col_ink : col_accent) : col_muted);
                            }

                            // Inline [Lock] compact icon pill
                            if (show_lck_pill) {
                                ui.rect_rounded(b_lock_x, row_y + 3 * sc, btn_sz, rh - 6 * sc, 4 * sc,
                                                e.locked ? col_amber : (hov_lck ? col_card_hi : col_card));
                                ui.icon(renderer::UiIcon::Lock, b_lock_x + btn_sz * 0.5f, row_y + rh * 0.5f, 10.5f * sc,
                                        e.locked ? col_ink : (hov_lck ? col_text : col_muted));
                            }

                            // Inline [Focus] compact icon pill (hover-only)
                            if (show_foc_pill) {
                                ui.rect_rounded(b_focus_x, row_y + 3 * sc, btn_sz, rh - 6 * sc, 4 * sc,
                                                hov_foc ? col_accent : col_card);
                                ui.icon(renderer::UiIcon::Focus, b_focus_x + btn_sz * 0.5f, row_y + rh * 0.5f, 11.0f * sc,
                                        hov_foc ? col_ink : col_muted);
                            }

                            if (rmb_short_click && hov_row && !panel_input_blocked) {
                                if (!is_entity_selected(static_cast<int>(i))) select_single(static_cast<int>(i));
                                else selected = static_cast<int>(i);
                                sync_tab(InspectorTab::Object);
                                show_ctx_menu_ = true;
                                ctx_menu_pos_ = {mx, my};
                                ctx_spawn_world_ = e.position;
                                ctx_opened_this_frame_ = true;
                                open_top_menu_ = -1;
                                open_vp_menu_ = -1;
                                show_play_menu_ = false;
                            }
                            if (lmb_press && !panel_input_blocked) {
                                if (hov_exp) {
                                    e.expanded = !e.expanded;
                                } else if (hov_vis) {
                                    toggle_entity_visible(static_cast<int>(i), world);
                                } else if (hov_col) {
                                    toggle_entity_collider(static_cast<int>(i));
                                } else if (hov_lck) {
                                    e.locked = !e.locked;
                                    toast((e.locked ? "Locked: " : "Unlocked: ") + e.name);
                                } else if (hov_foc) {
                                    select_single(static_cast<int>(i));
                                    sync_tab(InspectorTab::Object);
                                    focus_entity(static_cast<int>(i), &cam.position);
                                } else if (hov_row) {
                                    if (eyedropper_mode_ != EyedropperMode::None) {
                                        complete_eyedropper_pick(static_cast<int>(i), world);
                                    } else {
                                        if (ctrl) toggle_multi_select(static_cast<int>(i));
                                        else select_single(static_cast<int>(i));
                                        if (!ctrl && !e.locked) {
                                            outliner_drag_src_ = static_cast<int>(i);
                                            outliner_drag_start_ = {mx, my};
                                            outliner_drag_live_ = false;
                                        }
                                        sync_tab(InspectorTab::Object);
                                        if (lmb_dbl && !ctrl) {
                                            focus_entity(static_cast<int>(i), &cam.position);
                                        }
                                    }
                                }
                            }
                        }
                        row_y += row_h;

                        // Expanded VGEO Material Sub-Layers (per-layer Visibility [V], Collision [C], and Detach Body [B])
                        if (has_layers && e.expanded) {
                            const usize n_sl = std::min<usize>(e.vgeo_layer_names.size(), 64u);
                            const f32 sub_h = 25 * sc;
                            for (usize si = 0; si < n_sl; ++si) {
                                if (row_y >= list_top - 2 * sc && row_y + sub_h <= content_bot) {
                                    const u64 sbit = (1ull << si);
                                    const bool s_vis = ((e.vgeo_slice_mask & sbit) != 0ull);
                                    const bool s_col = ((e.vgeo_collision_mask & sbit) != 0ull);
                                    const bool is_proxy_only = !s_vis && s_col;
                                    const bool is_sl_sel = (selected == static_cast<int>(i) &&
                                                            selected_vgeo_slice_ == static_cast<i32>(si));
                                    const f32 sx = lx + lpad + 22 * sc, sw_r = inner_lw - 22 * sc, sh_r = sub_h - 3 * sc;
                                    // Right-aligned pills: [V] (22px) | [C] (22px) | [+] Detach (22px)
                                    const f32 pw = 21 * sc, pgap = 3 * sc;
                                    const f32 sd_x = sx + sw_r - pw - 2 * sc;
                                    const f32 sc_x = sd_x - pw - pgap;
                                    const f32 sv_x = sc_x - pw - pgap;
                                    const bool hov_sv = !panel_input_blocked && (mx >= sv_x && mx <= sv_x + pw && my >= row_y + 2 * sc && my <= row_y + sh_r - 2 * sc);
                                    const bool hov_sc = !panel_input_blocked && (mx >= sc_x && mx <= sc_x + pw && my >= row_y + 2 * sc && my <= row_y + sh_r - 2 * sc);
                                    const bool hov_sd = !panel_input_blocked && (mx >= sd_x && mx <= sd_x + pw && my >= row_y + 2 * sc && my <= row_y + sh_r - 2 * sc);
                                    const bool hov_sub = !panel_input_blocked && (mx >= sx && mx <= sx + sw_r && my >= row_y && my <= row_y + sh_r);

                                    const Vec4 row_bg = is_sl_sel
                                        ? renderer::ui_tint(col_card, col_accent, 0.24f)
                                        : (hov_sub ? col_card_hi : Vec4{1.0f, 1.0f, 1.0f, (s_vis || s_col) ? 0.025f : 0.010f});
                                    ui.rect_rounded(sx, row_y, sw_r, sh_r, 5 * sc, row_bg,
                                                    is_sl_sel ? col_accent : Vec4{0, 0, 0, 0}, is_sl_sel ? 1.0f * sc : 0.0f);
                                    const Vec3 sc_col = si < e.vgeo_layer_colors.size() ? e.vgeo_layer_colors[si] : Vec3{0.7f, 0.7f, 0.8f};
                                    ui.rect_rounded(sx + 5 * sc, row_y + 5 * sc, 10 * sc, sh_r - 10 * sc, 2.5f * sc,
                                                    {sc_col.x, sc_col.y, sc_col.z, s_vis ? 0.95f : (s_col ? 0.65f : 0.25f)});
                                    const f32 name_max_w = std::max(30.0f * sc, sv_x - (sx + 20 * sc) - 4 * sc);
                                    const Vec4 name_col = is_proxy_only ? col_accent : (s_vis ? col_text : col_disabled);
                                    ui.text(sx + 19 * sc, row_y + 4 * sc,
                                            renderer::ui_fit_label(ui, e.vgeo_layer_names[si], 10.8f * sc, name_max_w),
                                            10.8f * sc, name_col);

                                    // [V] Visual Visibility pill
                                    ui.rect_rounded(sv_x, row_y + 2 * sc, pw, sh_r - 4 * sc, 4 * sc,
                                                    s_vis ? (hov_sv ? col_green : renderer::ui_tint(col_card, col_green, 0.22f))
                                                          : (hov_sv ? col_danger : renderer::ui_tint(col_card, col_danger, 0.18f)));
                                    ui.text(sv_x + 6.5f * sc, row_y + 4 * sc, "V", 10.0f * sc,
                                            hov_sv ? col_ink : (s_vis ? col_green : col_danger));
                                    if (hov_sv) uictx.set_help("Layer.Vis", "Toggle render visibility for this layer (independent of Physics collision).");

                                    // [C] Physics Collision pill
                                    const Vec4 col_cyan{0.25f, 0.82f, 0.96f, 1.0f};
                                    ui.rect_rounded(sc_x, row_y + 2 * sc, pw, sh_r - 4 * sc, 4 * sc,
                                                    s_col ? (hov_sc ? col_cyan : renderer::ui_tint(col_card, col_cyan, 0.24f))
                                                          : (hov_sc ? col_card_hi : Vec4{1.0f, 1.0f, 1.0f, 0.04f}));
                                    ui.text(sc_x + 6.5f * sc, row_y + 4 * sc, "C", 10.0f * sc,
                                            hov_sc ? (s_col ? col_ink : col_text) : (s_col ? col_cyan : col_disabled));
                                    if (hov_sc) uictx.set_help("Layer.Col", "Toggle Jolt Physics collision for this layer (turn V off + C on for invisible Collision Proxy).");

                                    // [+] Detach Layer -> Independent Body pill
                                    ui.rect_rounded(sd_x, row_y + 2 * sc, pw, sh_r - 4 * sc, 4 * sc,
                                                    hov_sd ? col_amber : renderer::ui_tint(col_card, col_amber, 0.16f));
                                    ui.text(sd_x + 6.5f * sc, row_y + 4 * sc, "+", 10.5f * sc,
                                            hov_sd ? col_ink : col_amber);
                                    if (hov_sd) uictx.set_help("Layer.Detach", "Detach this layer into its own independent Scene Object / Physics Body.");

                                    if (lmb_press && hov_sv) {
                                        push_undo();
                                        e.vgeo_slice_mask ^= sbit;
                                        world.invalidate_contact_ao();
                                        world.invalidate_shadows();
                                        toast(std::format("{} visual layer: {}", s_vis ? "Hidden" : "Shown", e.vgeo_layer_names[si]));
                                    } else if (lmb_press && hov_sc) {
                                        push_undo();
                                        e.vgeo_collision_mask ^= sbit;
                                        if (!s_col) {
                                            e.has_collider = true;
                                            e.use_complex_collision = true;
                                        }
                                        rigid_world_renderer_ = &world;
                                        physics_world_dirty_ = true;
                                        scene_dirty = true;
                                        toast(std::format("{} collision on layer: {}", s_col ? "Disabled" : "Enabled", e.vgeo_layer_names[si]));
                                    } else if (lmb_press && hov_sd) {
                                        pending_vgeo_detach_ent_ = static_cast<int>(i);
                                        pending_vgeo_detach_slice_ = static_cast<i32>(si);
                                        pending_vgeo_detach_dynamic_ = false;
                                    } else if (lmb_press && hov_sub) {
                                        select_single(static_cast<int>(i));
                                        selected_vgeo_slice_ = static_cast<i32>(si);
                                        sec_obj_physics_ = true;
                                        sync_tab(InspectorTab::Object);
                                    }
                                }
                                row_y += sub_h;
                            }
                        }
                    }
                }
            } // end if (hier_root_open_)
            // Execute any deferred VGEO layer detach / split safely outside the entities loop!
            if (pending_vgeo_detach_ent_ >= 0) {
                const int d_ent = pending_vgeo_detach_ent_;
                const i32 d_sl = pending_vgeo_detach_slice_;
                const bool d_dyn = pending_vgeo_detach_dynamic_;
                pending_vgeo_detach_ent_ = -1;
                pending_vgeo_detach_slice_ = -1;
                pending_vgeo_detach_dynamic_ = false;
                if (d_sl == -2) {
                    (void)split_vgeo_to_separate_bodies(d_ent, world);
                } else if (d_sl >= 0) {
                    (void)detach_vgeo_slice_to_entity(d_ent, static_cast<u32>(d_sl), world, d_dyn);
                }
            }
            if (outliner_drag_src_ >= 0) {
                const bool src_ok = outliner_drag_src_ < static_cast<int>(entities.size());
                if (outliner_drag_live_ && lmb_down && src_ok) {
                    const CraftEntity& de = entities[static_cast<usize>(outliner_drag_src_)];
                    const std::string gl = de.parent_guid ? "Drop on a row to parent | empty space to unparent: " + de.name
                                                          : "Drop on a row to parent: " + de.name;
                    const f32 gw = ui.measure_text(gl, 11.0f * sc) + 14.0f * sc;
                    ui.rect_rounded(mx + 14.0f * sc, my + 6.0f * sc, gw, 20.0f * sc, 5.0f * sc, col_card, col_green, 1.0f * sc);
                    ui.text(mx + 21.0f * sc, uictx.text_y(my + 6.0f * sc, 20.0f * sc, 11.0f * sc), gl, 11.0f * sc, col_text);
                }
                if (!lmb_down) {
                    const bool in_list = mx >= lx && mx <= lx + lpad * 2.0f + inner_lw && my >= list_top && my <= content_bot;
                    if (outliner_drag_live_ && src_ok && in_list && !outliner_drag_over_row_ && entities[static_cast<usize>(outliner_drag_src_)].parent_guid != 0u) {
                        const int src = outliner_drag_src_;
                        if (set_entity_parent(src, -1)) toast("Unparented " + entities[static_cast<usize>(src)].name);
                    }
                    outliner_drag_src_ = -1;
                    outliner_drag_live_ = false;
                }
            }
            ui.pop_clip();
            const f32 max_scroll = std::max(0.0f, (row_y + left_scroll_[0]) - content_bot + 12 * sc);
            left_scroll_[0] = std::clamp(left_scroll_[0], 0.0f, max_scroll);
        } else {
            // ---- SMART BACKGROUND TASK & ENGINE PERFORMANCE MANAGER
            f32 ty = content_top - left_scroll_[2];
            auto vis_t = [&](f32 y, f32 h) { return y >= content_top - 2 * sc && y + h <= content_bot; };

            if (vis_t(ty, 18 * sc)) ui.text(lx + lpad, ty, "ACTIVE & QUEUED TASKS", theme.font_caption * sc, col_muted);
            ty += 20 * sc;

            if (import_job_) {
                const f32 ch = 82 * sc;
                if (vis_t(ty, ch)) {
                    const f32 prog = std::clamp(import_job_->progress.load(std::memory_order_relaxed), 0.0f, 1.0f);
                    const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - import_job_->t_start).count();
                    ui.rect_rounded(lx + lpad, ty, inner_lw, ch, theme.radius_md * sc, col_selected, renderer::ui_alpha(col_accent, 0.55f), 1.0f * sc);
                    ui.text(lx + lpad + 8 * sc, ty + 6 * sc, clip_name(import_job_->filename, 20), 13.0f * sc, col_text);
                    ui.text(lx + lpad + 8 * sc, ty + 23 * sc, clip_name(import_job_->get_stage(), 32), 11.0f * sc, col_muted);
                    ui.text(lx + lpad + 8 * sc, ty + 39 * sc, std::format("{:.0f}%  |  {:.1f}s", prog * 100.0f, secs), 11.0f * sc, renderer::kNovaStudioTheme.positive_text);
                    if (btn(lx + lpad + inner_lw - 66 * sc, ty + 6 * sc, 58 * sc, 22 * sc, "CANCEL", false, col_danger, 10.5f)) {
                        cancel_current_task();
                    }
                    ui.rect_rounded(lx + lpad + 8 * sc, ty + 60 * sc, inner_lw - 16 * sc, 10 * sc, 5 * sc, col_well);
                    ui.rect_rounded(lx + lpad + 8 * sc, ty + 60 * sc, std::max(8 * sc, (inner_lw - 16 * sc) * prog), 10 * sc, 5 * sc, col_accent);
                }
                ty += ch + 8 * sc;
            } else {
                if (vis_t(ty, 28 * sc)) {
                    ui.rect_rounded(lx + lpad, ty, inner_lw, 28 * sc, theme.radius_md * sc, col_well, col_border, 1.0f * sc);
                    ui.text(lx + lpad + 10 * sc, ty + 7 * sc, "Idle — Drop .glb or use FILES -> +IMPORT", 11.5f * sc, col_muted);
                }
                ty += 34 * sc;
            }

            // Queued imports with per-item remove
            for (usize qi = 0; qi < import_queue_.size(); ++qi) {
                const f32 qh = 26 * sc;
                if (vis_t(ty, qh)) {
                    ui.rect_rounded(lx + lpad, ty, inner_lw, qh - 3 * sc, 5 * sc, col_card, col_border, 1.0f);
                    ui.text(lx + lpad + 8 * sc, ty + 4 * sc, std::format("Q{}: {}", qi + 1, clip_name(import_queue_[qi].path.filename().string(), 22)), 11.5f * sc, col_muted);
                    if (btn(lx + lpad + inner_lw - 26 * sc, ty + 2 * sc, 22 * sc, qh - 7 * sc, "X", false, {0.88f, 0.30f, 0.30f, 1}, 10.5f)) {
                        import_queue_.erase(import_queue_.begin() + static_cast<std::ptrdiff_t>(qi));
                        break;
                    }
                }
                ty += qh;
            }

            // Live VGEO / Renderer Performance Controls
            ty += 6 * sc;
            if (vis_t(ty, 20 * sc)) {
                ui.rect(lx + lpad, ty, inner_lw, 1.2f * sc, col_border);
                ui.text(lx + lpad, ty + 6 * sc, "LIVE ENGINE & VGEO CONTROLS", 12.0f * sc, col_amber);
            }
            ty += 26 * sc;
            if (vis_t(ty, 28 * sc)) slider(8001, lx + lpad, ty, inner_lw, 28 * sc, "VGEO Detail (px)", render_controls.lod_pixel_error, 0.4f, 4.5f, col_accent, "%.1f");
            ty += 34 * sc;
            // Texture quality cap (render item 4.B) + live texture VRAM figures to decide on it.
            if (vis_t(ty, 26 * sc)) {
                static constexpr const char* kTq[] = {"Auto", "Ultra", "High 2K", "Medium 1K", "Low 512"};
                const u32 tq = std::min<u32>(render_controls.texture_quality, 4u);
                const u32 eff = world.texture_max_size();
                const std::string lbl = std::string("Textures: ") + kTq[tq] +
                    (tq == 0u ? (eff ? std::format(" ({} px)", eff) : std::string(" (full)")) : std::string());
                if (btn(lx + lpad, ty, inner_lw, 26 * sc, lbl, tq != 0u, col_accent, 11.0f)) {
                    render_controls.texture_quality = (tq + 1u) % 5u;
                    toast("Texture quality: applies to textures loaded from now on (reopen the scene for all)");
                }
            }
            ty += 30 * sc;
            if (vis_t(ty, 16 * sc)) {
                const auto ms = ui.device().texture_memory_stats();
                const auto mb = [](u64 b) { return static_cast<f64>(b) / (1024.0 * 1024.0); };
                ui.text(lx + lpad, ty, std::format("Tex VRAM {:.0f} MB | at 2K {:.0f} | 1K {:.0f} | 512 {:.0f}",
                                                   mb(ms.asset_bytes), mb(ms.asset_bytes_cap_2048),
                                                   mb(ms.asset_bytes_cap_1024), mb(ms.asset_bytes_cap_512)),
                        10.0f * sc, col_muted);
            }
            ty += 20 * sc;
            // Present mode: VSync caps the frame rate to the display; a frame that misses a refresh waits for the next.
            if (vis_t(ty, 26 * sc)) {
                const bool vs = render_controls.vsync;
                if (btn(lx + lpad, ty, inner_lw, 26 * sc,
                        std::string(vs ? "VSync: ON" : "VSync: OFF") + " | " + ui.device().present_mode_name(), vs,
                        col_accent, 11.0f)) {
                    render_controls.vsync = !render_controls.vsync;
                    toast(render_controls.vsync ? "VSync on: frame rate capped to the display refresh"
                                                : "VSync off: uncapped frame rate (MAILBOX, no tearing)");
                }
            }
            ty += 30 * sc;
            // Mesh streaming (render item 6): toggle + what it is doing.
            if (vis_t(ty, 26 * sc)) {
                const bool on = render_controls.mesh_streaming;
                if (btn(lx + lpad, ty, inner_lw, 26 * sc, on ? "Mesh Streaming: ON" : "Mesh Streaming: OFF", on,
                        col_green, 11.0f)) {
                    render_controls.mesh_streaming = !render_controls.mesh_streaming;
                    toast(render_controls.mesh_streaming
                              ? "Mesh streaming on: applies to meshes loaded from now on (reopen the scene for all)"
                              : "Mesh streaming off: streamed meshes go back to full detail");
                }
            }
            ty += 30 * sc;
            if (vis_t(ty, 16 * sc)) {
                const auto& ms = world.mesh_streaming_stats();
                const auto mbs = [](u64 b) { return static_cast<f64>(b) / (1024.0 * 1024.0); };
                const std::string line = ms.streamable > 0
                    ? std::format("Meshes {} full / {} far / {} unloaded | saves {:.0f} MB{}", ms.full, ms.proxy,
                                  ms.released, mbs(ms.saved_bytes),
                                  ms.loading ? std::format(" | loading {}", ms.loading) : std::string())
                    : std::string(ms.enabled ? "Mesh streaming: no streamable meshes yet" : "Mesh streaming off");
                ui.text(lx + lpad, ty, line, 10.0f * sc, col_muted);
            }
            ty += 20 * sc;
            // Texture mip streaming (render item 4.B): toggle + what it is doing.
            if (vis_t(ty, 26 * sc)) {
                const bool on = texture_streaming_on();
                if (btn(lx + lpad, ty, inner_lw, 26 * sc, on ? "Texture Streaming: ON" : "Texture Streaming: OFF", on,
                        col_green, 11.0f)) {
                    render_controls.texture_streaming = !render_controls.texture_streaming;
                    toast(render_controls.texture_streaming
                              ? "Texture streaming on: textures load sharper as you get closer"
                              : "Texture streaming off: every texture goes back to full resolution");
                }
            }
            ty += 30 * sc;
            if (vis_t(ty, 16 * sc)) {
                const auto& ss = world.texture_streaming_stats();
                const auto mb = [](u64 b) { return static_cast<f64>(b) / (1024.0 * 1024.0); };
                const std::string line = ss.enabled
                    ? std::format("Stream {} tex | {:.0f} / {:.0f} MB pool | want {:.0f} MB{}{}", ss.textures,
                                  mb(ss.resident_bytes), mb(ss.pool_bytes), mb(ss.wanted_bytes),
                                  ss.global_bias ? std::format(" | bias +{}", ss.global_bias) : std::string(),
                                  ss.loads_in_flight ? std::format(" | loading {}", ss.loads_in_flight) : std::string())
                    : std::string("Stream off: textures stay at full resolution");
                ui.text(lx + lpad, ty, line, 10.0f * sc, ss.global_bias ? col_amber : col_muted);
            }
            ty += 20 * sc;
            if (vis_t(ty, 28 * sc)) log_slider(8002, lx + lpad, ty, inner_lw, 28 * sc, "Camera Fly m/s", editor_fly_speed, 2.0f, 150.0f, col_green);
            ty += 34 * sc;
            if (vis_t(ty, 26 * sc)) {
                const f32 bw3 = (inner_lw - 10 * sc) / 3.0f;
                if (btn(lx + lpad,                   ty, bw3, 26 * sc, render_controls.ray_tracing ? "RT: ON" : "RT: OFF", render_controls.ray_tracing, col_amber, 11.0f)) render_controls.ray_tracing = !render_controls.ray_tracing;
                if (btn(lx + lpad + (bw3 + 5 * sc),  ty, bw3, 26 * sc, render_controls.frustum_culling ? "CULL: ON" : "CULL: OFF", render_controls.frustum_culling, col_green, 10.5f)) render_controls.frustum_culling = !render_controls.frustum_culling;
                const std::string aa_label = std::string("AA: ") + renderer::to_string(render_controls.anti_aliasing);
                if (btn(lx + lpad + (bw3 + 5 * sc) * 2, ty, bw3, 26 * sc, aa_label,
                        render_controls.anti_aliasing != renderer::AntiAliasing::None, col_accent, 11.0f)) {
                    switch (render_controls.anti_aliasing) {
                    case renderer::AntiAliasing::None: render_controls.anti_aliasing = renderer::AntiAliasing::FXAA; break;
                    case renderer::AntiAliasing::FXAA: render_controls.anti_aliasing = renderer::AntiAliasing::TAA; break;
                    case renderer::AntiAliasing::TAA: render_controls.anti_aliasing = renderer::AntiAliasing::TXAA; break;
                    case renderer::AntiAliasing::TXAA: render_controls.anti_aliasing = renderer::AntiAliasing::None; break;
                    }
                }
            }
            ty += 36 * sc;

            // Completed Task History
            if (vis_t(ty, 22 * sc)) {
                ui.rect(lx + lpad, ty, inner_lw, 1.2f * sc, col_border);
                ui.text(lx + lpad, ty + 7 * sc, "TASK HISTORY", 12.0f * sc, renderer::kNovaStudioTheme.positive_text);
                if (!task_history_.empty() && btn(lx + lpad + inner_lw - 56 * sc, ty + 4 * sc, 56 * sc, 20 * sc, "CLEAR", false, col_muted, 10.0f)) {
                    task_history_.clear();
                }
            }
            ty += 28 * sc;
            for (const auto& rec : task_history_) {
                const f32 rh = 36 * sc;
                if (vis_t(ty, rh)) {
                    ui.rect_rounded(lx + lpad, ty, inner_lw, rh - 3 * sc, 6 * sc, col_card, col_border, 1.0f);
                    const Vec4 badge = rec.ok ? (rec.status == "CACHE" ? col_green : col_accent) : Vec4{0.94f, 0.36f, 0.36f, 1};
                    ui.text(lx + lpad + 8 * sc, ty + 3 * sc, std::format("[{}] {}", rec.status, clip_name(rec.filename, 18)), 11.5f * sc, badge);
                    ui.text(lx + lpad + inner_lw - 42 * sc, ty + 3 * sc, std::format("{:.1f}s", rec.seconds), 10.5f * sc, col_muted);
                    ui.text(lx + lpad + 8 * sc, ty + 18 * sc, clip_name(rec.detail, 34), 10.0f * sc, col_muted);
                }
                ty += rh;
            }
            const f32 max_tscroll = std::max(0.0f, (ty + left_scroll_[2]) - content_bot + 12 * sc);
            left_scroll_[2] = std::clamp(left_scroll_[2], 0.0f, max_tscroll);
        }
        } // end if (left_panel_open)

        // ============================================================ IMAX FOCUS WAND & AUTO-FOCUS RETICLE OVERLAY
        if ((camera_rig.focus_pick_mode || (camera_rig.pilot_camera && camera_rig.lens.dof_strength > 0.005f)) &&
            !project_hub) {
            const f32 fx = camera_rig.focus_pick_mode ? mx : (m_x + camera_rig.focus_point_uv.x * m_w);
            const f32 fy = camera_rig.focus_pick_mode ? my : (m_y + camera_rig.focus_point_uv.y * m_h);
            const bool locked = camera_rig.focus_point_locked && !camera_rig.focus_pick_mode;
            const Vec4 rcol = camera_rig.focus_pick_mode ? Vec4{1.00f, 0.82f, 0.22f, 0.96f}
                            : (locked                    ? Vec4{0.22f, 0.96f, 0.56f, 0.90f}
                                                         : Vec4{0.26f, 0.88f, 1.00f, 0.65f});
            const f32 br = (camera_rig.focus_pick_mode ? 20.0f : 14.0f) * sc;
            const f32 arm = (camera_rig.focus_pick_mode ? 8.0f : 5.5f) * sc;
            const f32 th = (camera_rig.focus_pick_mode ? 2.0f : 1.5f) * sc;
            // 4 sleek IMAX cinema AF corner brackets
            ui.line(fx - br, fy - br, fx - br + arm, fy - br, th, rcol);
            ui.line(fx - br, fy - br, fx - br, fy - br + arm, th, rcol);
            ui.line(fx + br, fy - br, fx + br - arm, fy - br, th, rcol);
            ui.line(fx + br, fy - br, fx + br, fy - br + arm, th, rcol);
            ui.line(fx - br, fy + br, fx - br + arm, fy + br, th, rcol);
            ui.line(fx - br, fy + br, fx - br, fy + br - arm, th, rcol);
            ui.line(fx + br, fy + br, fx + br - arm, fy + br, th, rcol);
            ui.line(fx + br, fy + br, fx + br, fy + br - arm, th, rcol);
            // Center focus dot + pointer stem when Focus Wand is active
            ui.rect(fx - 1.5f * sc, fy - 1.5f * sc, 3.0f * sc, 3.0f * sc, rcol);
            if (camera_rig.focus_pick_mode) {
                ui.line(fx + br * 0.72f, fy + br * 0.72f, fx + br * 1.45f, fy + br * 1.45f, 2.4f * sc, rcol);
            }
            // Live distance & object telemetry tag beside the AF reticle
            const std::string tag = camera_rig.focus_pick_mode
                ? std::format("CLICK TO FOCUS  {:.2f}m  [{}]", camera_rig.target_focus_distance, camera_rig.focus_target_name)
                : (locked
                    ? std::format("AF LOCK  {:.2f}m  f/{:.1f}", camera_rig.lens.focus_distance, camera_rig.lens.aperture_fstop)
                    : std::format("AF-C  {:.2f}m  f/{:.1f}", camera_rig.lens.focus_distance, camera_rig.lens.aperture_fstop));
            const f32 af_tw = ui.measure_text(tag, 10.5f * sc) + 12.0f * sc;
            const f32 af_tx = std::clamp(fx + br + 8.0f * sc, m_x + 8.0f * sc, m_x + m_w - af_tw - 8.0f * sc);
            const f32 af_ty = std::clamp(fy - 10.0f * sc, m_y + 8.0f * sc, m_y + m_h - 24.0f * sc);
                ui.rect(af_tx, af_ty, af_tw, 20.0f * sc, renderer::ui_alpha(theme.well, 0.84f));
            ui.rect_outline(af_tx, af_ty, af_tw, 20.0f * sc, 1.0f * sc, rcol);
            ui.text(af_tx + 6.0f * sc, af_ty + 4.5f * sc, tag, 10.5f * sc, rcol);
        }

        // ============================================================ VIEWPORT COMPOSITION GUIDES OVERLAY
        if (camera_rig.pilot_camera && camera_rig.guide != renderer::CompositionOverlay::None) {
            f32 gx0 = 0.0f, gy0 = 0.0f, gx1 = W, gy1 = H;
            const f32 ta = renderer::aspect_guide_ratio(camera_rig.aspect);
            const f32 ca = W / std::max(H, 1.0f);
            if (ta > 0.01f) {
                if (ta > ca + 0.01f) {
                    const f32 bar = 0.5f * (1.0f - ca / ta) * H;
                    gy0 = bar; gy1 = H - bar;
                } else if (ta < ca - 0.01f) {
                    const f32 bar = 0.5f * (1.0f - ta / ca) * W;
                    gx0 = bar; gx1 = W - bar;
                }
            }
            const f32 gw = gx1 - gx0, gh = gy1 - gy0;
            const Vec4 gcol{0.96f, 0.98f, 1.0f, 0.28f};
            const Vec4 gcol_hi{0.76f, 0.48f, 1.0f, 0.45f};
            if (camera_rig.guide == renderer::CompositionOverlay::RuleOfThirds) {
                ui.line(gx0 + gw / 3.0f, gy0, gx0 + gw / 3.0f, gy1, 1.2f * sc, gcol);
                ui.line(gx0 + gw * 2.0f / 3.0f, gy0, gx0 + gw * 2.0f / 3.0f, gy1, 1.2f * sc, gcol);
                ui.line(gx0, gy0 + gh / 3.0f, gx1, gy0 + gh / 3.0f, 1.2f * sc, gcol);
                ui.line(gx0, gy0 + gh * 2.0f / 3.0f, gx1, gy0 + gh * 2.0f / 3.0f, 1.2f * sc, gcol);
            } else if (camera_rig.guide == renderer::CompositionOverlay::GoldenRatio) {
                const f32 phi0 = 0.381966f, phi1 = 0.618034f;
                ui.line(gx0 + gw * phi0, gy0, gx0 + gw * phi0, gy1, 1.2f * sc, gcol_hi);
                ui.line(gx0 + gw * phi1, gy0, gx0 + gw * phi1, gy1, 1.2f * sc, gcol_hi);
                ui.line(gx0, gy0 + gh * phi0, gx1, gy0 + gh * phi0, 1.2f * sc, gcol_hi);
                ui.line(gx0, gy0 + gh * phi1, gx1, gy0 + gh * phi1, 1.2f * sc, gcol_hi);
            } else if (camera_rig.guide == renderer::CompositionOverlay::Crosshair) {
                const f32 cx = gx0 + gw * 0.5f, cy_g = gy0 + gh * 0.5f;
                ui.line(cx - 24 * sc, cy_g, cx + 24 * sc, cy_g, 1.4f * sc, gcol_hi);
                ui.line(cx, cy_g - 24 * sc, cx, cy_g + 24 * sc, 1.4f * sc, gcol_hi);
                ui.line(gx0, cy_g, gx1, cy_g, 1.0f * sc, {1.0f, 1.0f, 1.0f, 0.14f});
                ui.line(cx, gy0, cx, gy1, 1.0f * sc, {1.0f, 1.0f, 1.0f, 0.14f});
            } else if (camera_rig.guide == renderer::CompositionOverlay::SafeFrames) {
                // 90% Action Safe + 80% Title Safe broadcast frames
                auto draw_box = [&](f32 inset, const Vec4& col) {
                    const f32 ix0 = gx0 + gw * inset, ix1 = gx1 - gw * inset;
                    const f32 iy0 = gy0 + gh * inset, iy1 = gy1 - gh * inset;
                    ui.line(ix0, iy0, ix1, iy0, 1.2f * sc, col);
                    ui.line(ix0, iy1, ix1, iy1, 1.2f * sc, col);
                    ui.line(ix0, iy0, ix0, iy1, 1.2f * sc, col);
                    ui.line(ix1, iy0, ix1, iy1, 1.2f * sc, col);
                };
                draw_box(0.05f, gcol);
                draw_box(0.10f, gcol_hi);
            }
        }

