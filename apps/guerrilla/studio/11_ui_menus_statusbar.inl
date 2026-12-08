        // ============================================================ NOVA STUDIO 1.0 — FROSTED STATUS BAR & REAL MENUS
        // Drawn at the top-most Z-layer so dropdowns, popovers & modals NEVER get clipped by any panel!

        // ---- A. 24px Bottom Studio Status Bar (FrostEd MP_Arras style: Errors/Warnings | Selection | Snap/Engine)
        if (!viewport_maximized) {
            const f32 sb_y = H - status_h;
            ui.rect(0.0f, sb_y, W, status_h, col_well); // #0a111d
            ui.rect(0.0f, sb_y, W, 1.0f * sc, col_border);

            const f32 sfs = 11.2f * sc;
            const f32 sty = sb_y + (status_h - sfs) * 0.5f;
            f32 slx = 10.0f * sc;

            // Left: Clickable Errors & Warnings Badge -> toggles live Output Log tab!
            const u32 n_err = log_buf_.error_count();
            const u32 n_wrn = log_buf_.warn_count();
            const std::string log_lbl = std::format("{} errors   {} warnings", n_err, n_wrn);
            const f32 lw_b = ui.measure_text(log_lbl, sfs) + 26.0f * sc;
            const bool hov_log = (mx >= slx && mx <= slx + lw_b && my >= sb_y && my <= H);
            if (hov_log || (content_browser_open && show_output_log)) {
                ui.rect_rounded(slx, sb_y + 2.0f * sc, lw_b, status_h - 4.0f * sc, 4.0f * sc,
                                show_output_log ? col_selected : col_card);
            }
            const Vec4 dot_c = n_err > 0 ? col_danger : (n_wrn > 0 ? col_amber : col_green);
            ui.circle_filled(slx + 9.0f * sc, sb_y + status_h * 0.5f, 3.4f * sc, dot_c, 10);
            ui.text(slx + 18.0f * sc, sty, log_lbl, sfs,
                    n_err > 0 ? col_danger : (n_wrn > 0 ? col_amber : col_muted));
            if (hov_log && lmb_press) {
                if (content_browser_open && show_output_log) {
                    show_output_log = false;
                } else {
                    content_browser_open = true;
                    show_output_log = true;
                }
            }
            slx += lw_b + 8.0f * sc;
            ui.rect(slx, sb_y + 5.0f * sc, 1.0f * sc, status_h - 10.0f * sc, col_border);
            slx += 10.0f * sc;

            // Center-Left: Live Selection Telemetry or Multi-Select Count
            if (multi_selected_.size() > 1u) {
                ui.text(slx, sty, std::format("Selected: {} objects  (Move Gizmo moves group | Ctrl+Click toggles)", multi_selected_.size()),
                        sfs, col_accent);
            } else if (selected >= 0 && selected < static_cast<int>(entities.size())) {
                const auto& se = entities[static_cast<usize>(selected)];
                const std::string sel_s = std::format("Selected: {}  ({:.2f}, {:.2f}, {:.2f})",
                                                      se.name, se.position.x, se.position.y, se.position.z);
                ui.text(slx, sty, sel_s, sfs, col_muted);
            } else {
                ui.text(slx, sty, std::format("Scene: {} objects  |  RMB+WASD Fly  |  Ctrl+Space Content Browser", entities.size()),
                        sfs, col_muted);
            }

            // Right-Aligned Interactive Status Chips: [Audio Pro v2] | [Assets N] | [Snap 0.25m]
            f32 srx = W - 10.0f * sc;
            {
                const std::string aud_s = "Audio: Pro v2 HRTF";
                const f32 aw = ui.measure_text(aud_s, sfs) + 12.0f * sc;
                srx -= aw;
                ui.text(srx + 6.0f * sc, sty, aud_s, sfs, col_muted);
                srx -= 8.0f * sc;
                ui.rect(srx, sb_y + 5.0f * sc, 1.0f * sc, status_h - 10.0f * sc, col_border);
                srx -= 8.0f * sc;
            }
            {
                const auto snap_sb = asset_vfs_.snapshot();
                const usize n_assets = snap_sb ? snap_sb->all_entries.size() : 0;
                const std::string as_s = std::format("Assets: {}", n_assets);
                const f32 aw = ui.measure_text(as_s, sfs) + 12.0f * sc;
                srx -= aw;
                const bool hov = (mx >= srx && mx <= srx + aw && my >= sb_y && my <= H);
                if (hov) ui.rect_rounded(srx, sb_y + 2.0f * sc, aw, status_h - 4.0f * sc, 4.0f * sc, col_card);
                ui.text(srx + 6.0f * sc, sty, as_s, sfs, hov ? col_text : col_muted);
                if (hov && lmb_press) { content_browser_open = true; show_output_log = false; }
                srx -= 8.0f * sc;
                ui.rect(srx, sb_y + 5.0f * sc, 1.0f * sc, status_h - 10.0f * sc, col_border);
                srx -= 8.0f * sc;
            }
            {
                const std::string sn_s = std::format("Snap: {} / {} / {}",
                    snap_enabled ? std::format("{:g} m", snap_step) : std::string("off"),
                    rot_snap_enabled ? std::format("{:g} deg", rot_snap_deg) : std::string("off"),
                    scale_snap_enabled ? std::format("{:g}", scale_snap_step) : std::string("off"));
                const f32 sw_s = ui.measure_text(sn_s, sfs) + 14.0f * sc;
                srx -= sw_s;
                const bool hov = (mx >= srx && mx <= srx + sw_s && my >= sb_y && my <= H);
                if (hov) ui.rect_rounded(srx, sb_y + 2.0f * sc, sw_s, status_h - 4.0f * sc, 4.0f * sc, col_card);
                ui.text(srx + 7.0f * sc, sty, sn_s, sfs,
                        (snap_enabled || rot_snap_enabled || scale_snap_enabled || hov) ? col_text : col_muted);
                if (hov && lmb_press) {
                    snap_enabled = !snap_enabled; // quick toggle for grid snap; values live in the toolbar menus
                    toast(snap_enabled ? "Grid snap on" : "Grid snap off");
                }
                srx -= 8.0f * sc;
                ui.rect(srx, sb_y + 5.0f * sc, 1.0f * sc, status_h - 10.0f * sc, col_border);
                srx -= 8.0f * sc;
            }
            {
                const std::string sf_s = surface_snap_enabled ? "Surface: LOCK" : "Surface: OFF";
                const f32 sfw = ui.measure_text(sf_s, sfs) + 14.0f * sc;
                srx -= sfw;
                const bool hov = (mx >= srx && mx <= srx + sfw && my >= sb_y && my <= H);
                if (hov) ui.rect_rounded(srx, sb_y + 2.0f * sc, sfw, status_h - 4.0f * sc, 4.0f * sc, col_card);
                ui.text(srx + 7.0f * sc, sty, sf_s, sfs, (surface_snap_enabled || hov) ? col_text : col_muted);
                if (hov && lmb_press) {
                    surface_snap_enabled = !surface_snap_enabled;
                    toast(surface_snap_enabled ? "Surface Contact Lock ON (Zero Penetration)" : "Surface Contact Lock OFF");
                }
                srx -= 8.0f * sc;
                ui.rect(srx, sb_y + 5.0f * sc, 1.0f * sc, status_h - 10.0f * sc, col_border);
                srx -= 8.0f * sc;
            }
            {
                const char* ws_lbl = (workspace_mode_ == 1) ? "Blueprint"
                                   : (workspace_mode_ == 2) ? "Anim"
                                   : (workspace_mode_ == 3) ? "Debug"
                                                            : workspace_name(active_workspace);
                const std::string ws_s = std::format("WS: {}", ws_lbl);
                const f32 wsw = ui.measure_text(ws_s, sfs) + 14.0f * sc;
                srx -= wsw;
                const bool hov = (mx >= srx && mx <= srx + wsw && my >= sb_y && my <= H);
                if (hov) ui.rect_rounded(srx, sb_y + 2.0f * sc, wsw, status_h - 4.0f * sc, 4.0f * sc, col_card);
                ui.text(srx + 7.0f * sc, sty, ws_s, sfs, hov ? col_text : col_muted);
                if (hov && lmb_press) {
                    const u8 next_ws = static_cast<u8>((static_cast<u8>(active_workspace) + 1u) % 5u);
                    apply_workspace_preset(static_cast<WorkspacePreset>(next_ws), world, cam);
                }
            }
        }

        // ---- A1. CRISP GLOWING DOCK SPLITTER HANDLES (Zero visual noise when idle; smooth Azure glow on hover/drag!)
        if (!viewport_maximized) {
            const Vec4 sp_col_hi  = col_accent;
            const Vec4 sp_col_hov = renderer::ui_alpha(col_accent, 0.72f);
            const bool bl_on = left_panel_open && content_browser_open && (hov_split_bl || active_dock_splitter == 9);
            const bool br_on = right_panel_open && content_browser_open && (hov_split_br || active_dock_splitter == 10);
            if (left_panel_open && (hov_split_l || active_dock_splitter == 1 || bl_on)) {
                const f32 sx = nav_rail_w + gap + left_w + gap * 0.5f;
                const f32 sy0 = top_h + gap + 4.0f * sc;
                const f32 sh_l = std::max(24.0f * sc, (H - status_h - cb_h - gap * 2.0f) - sy0);
                const Vec4 c = (active_dock_splitter == 1 || active_dock_splitter == 9) ? sp_col_hi : sp_col_hov;
                ui.rect_rounded(sx - 1.25f * sc, sy0, 2.5f * sc, sh_l, 1.25f * sc, c);
                ui.rect_rounded(sx - 2.5f * sc, sy0 + sh_l * 0.5f - 22.0f * sc, 5.0f * sc, 44.0f * sc, 2.5f * sc, c);
            }
            if (right_panel_open && (hov_split_r || active_dock_splitter == 2 || br_on)) {
                const f32 sx = W - right_w - gap * 1.5f;
                const f32 sy0 = top_h + gap + 4.0f * sc;
                const f32 sh_r = std::max(24.0f * sc, (H - status_h - gap - 4.0f * sc) - sy0);
                const Vec4 c = (active_dock_splitter == 2 || active_dock_splitter == 10) ? sp_col_hi : sp_col_hov;
                ui.rect_rounded(sx - 1.25f * sc, sy0, 2.5f * sc, sh_r, 1.25f * sc, c);
                ui.rect_rounded(sx - 2.5f * sc, sy0 + sh_r * 0.5f - 22.0f * sc, 5.0f * sc, 44.0f * sc, 2.5f * sc, c);
            }
            if (content_browser_open && (hov_split_b || active_dock_splitter == 3 || bl_on || br_on)) {
                const f32 sy = H - status_h - cb_h - gap * 1.5f;
                const f32 sx0 = nav_rail_w + gap + 4.0f * sc;
                const f32 sx1 = (right_panel_open ? (W - right_w - gap * 2.0f) : (W - gap)) - 4.0f * sc;
                const f32 sw_b = std::max(24.0f * sc, sx1 - sx0);
                const Vec4 c = (active_dock_splitter == 3 || active_dock_splitter == 9 || active_dock_splitter == 10) ? sp_col_hi : sp_col_hov;
                ui.rect_rounded(sx0, sy - 1.25f * sc, sw_b, 2.5f * sc, 1.25f * sc, c);
                ui.rect_rounded(sx0 + sw_b * 0.5f - 26.0f * sc, sy - 2.5f * sc, 52.0f * sc, 5.0f * sc, 2.5f * sc, c);
            }
            if (bl_on) {
                const f32 cx = nav_rail_w + gap + left_w + gap * 0.5f;
                const f32 cy = H - status_h - cb_h - gap * 1.5f;
                const f32 kr = 6.0f * sc;
                ui.rect_rounded(cx - kr, cy - kr, kr * 2.0f, kr * 2.0f, kr, sp_col_hi, col_text, 1.0f * sc);
            }
            if (br_on) {
                const f32 cx = W - right_w - gap * 1.5f;
                const f32 cy = H - status_h - cb_h - gap * 1.5f;
                const f32 kr = 6.0f * sc;
                ui.rect_rounded(cx - kr, cy - kr, kr * 2.0f, kr * 2.0f, kr, sp_col_hi, col_text, 1.0f * sc);
            }
        }

        // ---- A2. PHASE 4: FLOATING DRAGGABLE & 8-EDGE RESIZABLE WINDOWS (Z-Ordered above docked panels, below top dropdowns!)
        {
            const bool saved_blocked = uictx.blocked;
            uictx.blocked = (!editor_mode && play_mouse_captured) || (active_dock_splitter != 0) ||
                            (open_top_menu_ >= 0) || (open_vp_menu_ >= 0) || (open_snap_menu_ >= 0) || (dual_shading_menu_pane_ >= 0) || show_play_menu_ || show_ctx_menu_ ||
                            show_tab_plus_menu_ || show_tools_overflow_menu_ || show_shortcuts_modal_ || show_about_modal_ || show_exit_dialog_ ||
                            show_file_menu_ || show_add_menu_ || cb_ctx_menu_open_;
            draw_floating_windows(uictx, ui, world, input, cam, sc, lmb_dbl);
            if (!mat_graph_.pending_spawn_model.empty()) {
                const auto sp = std::move(mat_graph_.pending_spawn_model);
                mat_graph_.pending_spawn_model.clear();
                spawn_model_files({sp});
            }
            if (uictx.desired_cursor != platform::CursorShape::Arrow) {
                desired_cursor = uictx.desired_cursor;
            }
            uictx.blocked = saved_blocked;
        }

        // ---- B. Shared AAA Cascading Menu Builder (Checkmarks, Shortcuts, Separators, Disabled items!)
        struct MenuItemDef {
            std::string_view label;
            std::string_view shortcut;
            bool is_sep = false;
            bool has_check = false;
            bool checked = false;
            bool disabled = false;
            std::function<void()> on_click;
        };

        auto render_dropdown = [&](f32 x_anchor, f32 y_anchor, f32 min_w,
                                   const std::vector<MenuItemDef>& items, int& open_slot, bool trigger_hit_this_frame) {
            const f32 row_h = 28.0f * sc;
            const f32 sep_h = 9.0f * sc;
            f32 total_h = 10.0f * sc;
            f32 max_w = min_w * sc;
            for (const auto& it : items) {
                if (it.is_sep) { total_h += sep_h; continue; }
                total_h += row_h;
                const f32 lw = ui.measure_text(it.label, 12.5f * sc);
                const f32 sw_k = it.shortcut.empty() ? 0.0f : (ui.measure_text(it.shortcut, 11.0f * sc) + 24.0f * sc);
                max_w = std::max(max_w, lw + sw_k + 46.0f * sc);
            }
            const f32 mx0 = std::clamp(x_anchor, 6.0f * sc, std::max(6.0f * sc, W - max_w - 6.0f * sc));
            const f32 my0 = std::clamp(y_anchor, 6.0f * sc, std::max(6.0f * sc, H - total_h - 6.0f * sc));
            uictx.panel_frame(mx0, my0, max_w, total_h, true);

            f32 cy_m = my0 + 5.0f * sc;
            bool handled = false;
            for (const auto& it : items) {
                if (it.is_sep) {
                    ui.rect(mx0 + 10.0f * sc, cy_m + 4.0f * sc, max_w - 20.0f * sc, 1.0f * sc, col_border);
                    cy_m += sep_h;
                    continue;
                }
                const bool hov = !it.disabled && mx >= mx0 + 4.0f * sc && mx <= mx0 + max_w - 4.0f * sc &&
                                 my >= cy_m && my <= cy_m + row_h;
                if (hov) {
                    ui.rect_rounded(mx0 + 4.0f * sc, cy_m, max_w - 8.0f * sc, row_h, 6.0f * sc,
                                    lmb_down ? theme.card_pressed : col_selected);
                }
                if (it.has_check && it.checked) {
                    const f32 cx_k = mx0 + 14.0f * sc;
                    const f32 cy_k = cy_m + row_h * 0.5f;
                    ui.line(cx_k - 3.5f * sc, cy_k, cx_k - 0.8f * sc, cy_k + 3.0f * sc, 1.8f * sc, col_accent);
                    ui.line(cx_k - 0.8f * sc, cy_k + 3.0f * sc, cx_k + 4.5f * sc, cy_k - 3.2f * sc, 1.8f * sc, col_accent);
                }
                const Vec4 fg = it.disabled ? col_disabled : col_text;
                ui.text(mx0 + 26.0f * sc, cy_m + (row_h - 12.5f * sc) * 0.5f, it.label, 12.5f * sc, fg);
                if (!it.shortcut.empty()) {
                    const f32 sw_k = ui.measure_text(it.shortcut, 11.0f * sc);
                    ui.text(mx0 + max_w - sw_k - 12.0f * sc, cy_m + (row_h - 11.0f * sc) * 0.5f,
                            it.shortcut, 11.0f * sc, it.disabled ? col_disabled : col_muted);
                }
                if (hov && lmb_press && !trigger_hit_this_frame && it.on_click) {
                    open_slot = -1;
                    it.on_click();
                    handled = true;
                    break;
                }
                cy_m += row_h;
            }
            const bool inside = (mx >= mx0 && mx <= mx0 + max_w && my >= my0 && my <= my0 + total_h);
            if (!handled && ((lmb_press && !inside && !trigger_hit_this_frame) || input.was_pressed(platform::Key::Escape))) {
                open_slot = -1;
            }
        };

        // ---- C. Real Top Menu Bar Dropdowns (0=Project, 1=Edit, 2=Scene, 3=Assets, 4=Tools, 5=Window, 6=Help)
        if (open_top_menu_ >= 0 && open_top_menu_ < 7) {
            std::vector<MenuItemDef> m;
            const bool has_sel = (selected >= 0 && selected < static_cast<int>(entities.size()));
            switch (open_top_menu_) {
            case 0: // Project
                m = {
                    {"New Project...",          "",        false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::NewEmpty, world); }},
                    {"Open Project...",         "Ctrl+O",  false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::OpenProject, world); }},
                    {"", "", true},
                    {"Save Scene",              "Ctrl+S",  false, false, false, false, [&]{ (void)save_active_scene(); }},
                    {"Save Scene As...",        "Ctrl+Shift+S", false, false, false, false, [&]{ (void)save_scene_as(); }},
                    {"Import Scene...",         "",        false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::ImportLegacy, world); }},
                    {"", "", true},
                    {"Export Standalone Game...", "",      false, false, false, false, [&]{ open_export_game_window(); }},
                    {"", "", true},
                    {"Project Hub",             "",        false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::Home, world); }},
                    {"Exit NOVA Studio",        "Alt+F4",  false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::ExitApp, world); }},
                };
                break;
            case 1: // Edit
                m = {
                    {"Undo",            "Ctrl+Z", false, false, false, !can_undo(), [&]{ undo(world); }},
                    {"Redo",            "Ctrl+Shift+Z", false, false, false, !can_redo(), [&]{ redo(world); }},
                    {"Chrono Timeline Scrubber", "Ctrl+H", false, true, chrono_hud_pinned_, false, [&]{
                        flush_undo();
                        chrono_hud_pinned_ = !chrono_hud_pinned_;
                        if (chrono_hud_pinned_) chrono_hud_timer_ = 4.0f;
                    }},
                    {"", "", true},
                    {"Duplicate",       "Ctrl+D", false, false, false, !has_sel, [&]{
                        duplicate_selected_entities(world);
                    }},
                    {"Delete Selected", "Del",    false, false, false, !has_sel, [&]{ if (has_sel) delete_entity(selected, world); }},
                    {"", "", true},
                    {"Hide / Show Selected", "H",     false, false, false, !has_sel, [&]{ if (has_sel) toggle_entity_visible(selected, world); }},
                    {"Show All Objects",     "Alt+H", false, false, false, false,    [&]{ show_all_entities(world); }},
                    {"Solo Selected",        "I",     false, true, solo_active_, !has_sel, [&]{ solo_selected(world); }},
                    {"Toggle Collider",      "C",     false, false, false, !has_sel, [&]{ if (has_sel) toggle_entity_collider(selected); }},
                };
                break;
            case 2: // Scene
                m = {
                    {"New Empty Level",             "", false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::OpenEmptyLevel, world); }},
                    {"Empty Level (Pitch Black)",   "", false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::OpenPitchBlackEmptyLevel, world); }},
                    {"3D Tech Showcase",            "", false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::OpenTechShowcaseDemo, world); }},
                    {"Destruction Arena",           "", false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::OpenFractureArena, world); }},
                    {"Lighting & Water Studio",     "", false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::OpenShaderBenchmark, world); }},
                    {"ROSE De mai Showcase (RT)",   "", false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::OpenRoseDeMaiShowcase, world); }},
            {"Night PBR Studio",            "", false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::OpenLimestoneFloor, world); }},
                    {"Grey-Box GI Level",           "", false, false, false, false, [&]{ win_action = request_project_action(ProjectAction::OpenClayGi, world); }},
                    {"", "", true},
                    {"Add Actor / Light / FX...",   "+", false, false, false, false, [&]{ show_add_menu_ = true; add_menu_pos_ = {top_menu_x_[2], top_h + 6.0f * sc}; }},
                    {"Toggle MegaLights Showcase",  "F9", false, true, megalights_showcase_, false, [&]{ toggle_megalights_showcase(cam.position); }},
                    {"", "", true},
                    {"Enter Play Mode",             "F5", false, false, false, false, [&]{ exit_mesh_edit_mode(); enter_play_mode(); }},
                };
                break;
            case 3: // Assets
                m = {
                    {"Import 3D Model (.glb/.gltf/.fbx/.obj)...",     "", false, false, false, false, [&]{ spawn_model_files(open_model_files_dialog()); }},
                    {"Import 360 HDRI / EXR Environment...", "", false, false, false, false, [&]{
                        const auto p = open_hdri_file_dialog();
                        if (!p.empty()) (void)load_hdri_file(p, world, true);
                    }},
                    {"Import Assets into Folder...",        "", false, false, false, false, [&]{
                        const auto files = open_any_assets_dialog();
                        if (!files.empty()) {
                            const std::string tf = (cb_current_folder_ == "__prefabs__") ? std::string{} : cb_current_folder_;
                            (void)asset_vfs_.import_files_into(tf, files, tf.empty());
                        }
                    }},
                    {"", "", true},
                    {"New Folder",              "", false, false, false, false, [&]{
                        content_browser_open = true; show_output_log = false;
                        const std::string tf = (cb_current_folder_ == "__prefabs__") ? std::string{} : cb_current_folder_;
                        const std::string c = asset_vfs_.create_folder(tf, "New Folder");
                        if (!c.empty()) { cb_selected_rel_ = c; cb_renaming_rel_ = c; cb_rename_buf_ = std::filesystem::path(c).filename().string(); focused_text_id = 9202u; }
                    }},
                    {"New PBR Material Asset",  "", false, false, false, false, [&]{
                        content_browser_open = true; show_output_log = false;
                        const std::string tf = (cb_current_folder_ == "__prefabs__") ? std::string{} : cb_current_folder_;
                        const std::string mat = asset_vfs_.create_material_asset(tf, "New_Material");
                        if (!mat.empty()) { cb_selected_rel_ = mat; toast("Created material: " + mat); }
                    }},
                    {"", "", true},
                    {"Browse Built-In Prefabs", "", false, false, false, false, [&]{ content_browser_open = true; show_output_log = false; cb_navigate_to("__prefabs__", true); }},
                    {"Rescan Assets Folder",    "", false, false, false, false, [&]{ asset_vfs_.rescan_now(); toast("Assets rescanned"); }},
                    {"Reveal Assets in Explorer", "", false, false, false, false, [&]{ asset_vfs_.reveal_in_explorer(cb_current_folder_ == "__prefabs__" ? "" : cb_current_folder_); }},
                };
                break;
            case 4: // Tools
                m = {
                    {"3D Mesh Modeler",             "Tab", false, true, mesh_edit.active, false, [&]{ sync_tab(mesh_edit.active ? InspectorTab::Object : InspectorTab::Model); }},
                    {"Camera & Lens Studio",   "",    false, true, inspector_tab == InspectorTab::Camera, false, [&]{ sync_tab(InspectorTab::Camera); }},
                    {"Sky, Sun & Atmosphere",       "",    false, true, inspector_tab == InspectorTab::Lighting, false, [&]{ sync_tab(InspectorTab::Lighting); }},
                    {"Render Engine & Ray Tracing", "",    false, true, inspector_tab == InspectorTab::Render, false, [&]{ sync_tab(InspectorTab::Render); }},
                    {"Physics, Water & Audio FX",   "",    false, true, inspector_tab == InspectorTab::Physics, false, [&]{ sync_tab(InspectorTab::Physics); }},
                    {"", "", true},
                    {"Smart Retopology",            "Shift+R", false, true, win_retopo_.open, false, [&]{
                        if (win_retopo_.open) win_retopo_.open = false; else open_retopo_window();
                    }},
                    {"Smart Building",              "",    false, true, sgb_active_, false, [&]{ toggle_sgb_tool(); }},
                    {"Bake AI NavMesh",             "",    false, false, false, false, [&]{ (void)bake_scene_navmesh(world, false); }},
                    {"AI NavMesh Settings...",      "",    false, true, win_navmesh_.open, false, [&]{
                        win_navmesh_.open = !win_navmesh_.open;
                        if (win_navmesh_.open) { win_navmesh_.minimized = false; win_navmesh_.z_order = ++floating_z_counter_; }
                    }},
                    {"Show NavMesh Overlay",        "",    false, true, show_navmesh_overlay_, false, [&]{
                        show_navmesh_overlay_ = !show_navmesh_overlay_;
                        if (show_navmesh_overlay_ && !navmesh_.valid()) (void)bake_scene_navmesh(world, false);
                    }},
                    {"", "", true},
                    {"World Environment & Wind",    "",    false, true, win_wind_env_.open, false, [&]{
                        win_wind_env_.open = !win_wind_env_.open;
                        if (win_wind_env_.open) { win_wind_env_.minimized = false; win_wind_env_.z_order = ++floating_z_counter_; }
                    }},
                    {"View / Forces Overlay Panel", "",    false, true, win_view_forces_.open, false, [&]{
                        win_view_forces_.open = !win_view_forces_.open;
                        if (win_view_forces_.open) { win_view_forces_.minimized = false; win_view_forces_.z_order = ++floating_z_counter_; }
                    }},
                    {"Play Mode Debug Hotkeys (N/J/H)", "", false, true, play_debug_hotkeys, false, [&]{
                        play_debug_hotkeys = !play_debug_hotkeys;
                        toast(play_debug_hotkeys ? "Play Debug Hotkeys ON (N=Spawn AI, J=Ragdoll, H=Hit)"
                                                 : "Play Debug Hotkeys OFF (clean game input)");
                    }},
                    {"", "", true},
                    {"Capture 4K RAW Screenshot",   "F12", false, false, false, false, [&]{ raw_screenshot_req = true; }},
                    {"Record 60fps MP4 Video",      "F4",  false, true, stream_rec_active, false, [&]{ stream_rec_toggle_req = true; }},
                };
                break;
            case 5: // Window
                m = {
                    {"Scene Hierarchy",      "",           false, true, left_panel_open, false, [&]{ left_panel_open = !left_panel_open; viewport_maximized = false; }},
                    {"Inspector",            "",           false, true, right_panel_open, false, [&]{ right_panel_open = !right_panel_open; viewport_maximized = false; }},
                    {"Content Browser",      "Ctrl+Space", false, true, content_browser_open && !show_output_log, false, [&]{
                        if (content_browser_open && !show_output_log) content_browser_open = false;
                        else { content_browser_open = true; show_output_log = false; viewport_maximized = false; }
                    }},
                    {"Output Log",           "",           false, true, content_browser_open && show_output_log, false, [&]{
                        if (content_browser_open && show_output_log) show_output_log = false;
                        else { content_browser_open = true; show_output_log = true; viewport_maximized = false; }
                    }},
                    {"GPU Profiler Overlay", "F3",         false, true, show_gpu_profiler, false, [&]{ show_gpu_profiler = !show_gpu_profiler; }},
                    {"Actor Graph Wiring (Beta)", "",      false, true, actor_graph_wiring_, false, [&]{
                        actor_graph_wiring_ = !actor_graph_wiring_;
                        reset_wiring_runtime();
                        toast(actor_graph_wiring_ ? "Event Wiring now runs on the Actor Graph event bus (Play mode)"
                                                  : "Event Wiring back on the legacy path");
                    }},
                    {"", "", true},
                    {"UI Scale 75%  (Dense)",   "",        false, true, std::abs(ui_scale_pref_ - 0.75f) < 0.01f, false, [&]{ ui_scale_pref_ = 0.75f; }},
                    {"UI Scale 87%  (Compact)", "",        false, true, std::abs(ui_scale_pref_ - 0.875f) < 0.01f, false, [&]{ ui_scale_pref_ = 0.875f; }},
                    {"UI Scale 100%",        "",           false, true, std::abs(ui_scale_pref_ - 1.0f) < 0.01f, false, [&]{ ui_scale_pref_ = 1.0f; }},
                    {"UI Scale 112%",        "",           false, true, std::abs(ui_scale_pref_ - 1.125f) < 0.01f, false, [&]{ ui_scale_pref_ = 1.125f; }},
                    {"UI Scale 125%",        "",           false, true, std::abs(ui_scale_pref_ - 1.25f) < 0.01f, false, [&]{ ui_scale_pref_ = 1.25f; }},
                    {"", "", true},
                    {"World Env & Wind (Float)", "",       false, true, win_wind_env_.open, false, [&]{
                        win_wind_env_.open = !win_wind_env_.open;
                        if (win_wind_env_.open) { win_wind_env_.minimized = false; win_wind_env_.z_order = ++floating_z_counter_; }
                    }},
                    {"View / Forces (Float)",    "",       false, true, win_view_forces_.open, false, [&]{
                        win_view_forces_.open = !win_view_forces_.open;
                        if (win_view_forces_.open) { win_view_forces_.minimized = false; win_view_forces_.z_order = ++floating_z_counter_; }
                    }},
                    {"PBR Material Graph (Float)","",      false, true, win_mat_graph_.open, false, [&]{
                        if (win_mat_graph_.open) win_mat_graph_.open = false;
                        else open_material_graph_for_selected(&world);
                    }},
                    {"Smart Rig Studio (Float)", "",       false, true, win_rig_studio_.open, false, [&]{
                        if (win_rig_studio_.open) win_rig_studio_.open = false;
                        else open_rig_studio();
                    }},
                    {"Pawn Blueprint Studio (TPS/FPS)", "", false, true, win_pawn_studio_.open, false, [&]{
                        if (win_pawn_studio_.open) close_dock_tab(4);
                        else open_pawn_studio(dock_split_mode_);
                    }},
                    {"Game UI Studio (HTML / HUD / Notify)", "", false, true, win_game_ui_studio_.open, false, [&]{
                        if (win_game_ui_studio_.open) close_dock_tab(12);
                        else open_game_ui_studio(false);
                    }},
                    {"Explosion Studio (3D GPU Fluid & Blast)", "", false, true, win_explosion_studio_.open, false, [&]{
                        if (win_explosion_studio_.open) close_dock_tab(13);
                        else open_explosion_studio(false);
                    }},
                    {"Level Wiring (Event Wiring Graph)", "", false, true, win_level_wiring_.open, false, [&]{
                        if (win_level_wiring_.open) close_dock_tab(14);
                        else open_level_wiring(false);
                    }},
                    {"Profiler & Logic Debugger (CPU/GPU/BP)", "", false, true, win_profiler_debugger_.open, false, [&]{
                        if (win_profiler_debugger_.open) close_dock_tab(15);
                        else open_profiler_debugger(dock_split_mode_);
                    }},
                    {"Particle FX Studio (.nova.fx.json)", "", false, true, win_particle_fx_studio_.open, false, [&]{
                        if (win_particle_fx_studio_.open) close_dock_tab(16);
                        else open_particle_fx_studio(dock_split_mode_);
                    }},
                    {"Cutscene Sequencer (.nova.cutscene.json)", "", false, true, win_cutscene_sequencer_.open, false, [&]{
                        if (win_cutscene_sequencer_.open) close_dock_tab(17);
                        else open_cutscene_sequencer(dock_split_mode_);
                    }},
                    {"Localization Studio (.nova.loc.json)", "", false, true, win_localization_studio_.open, false, [&]{
                        if (win_localization_studio_.open) close_dock_tab(18);
                        else open_localization_studio(dock_split_mode_);
                    }},
                    {"World Partition & Streaming (LOD/Occ)", "", false, true, win_world_streaming_.open, false, [&]{
                        if (win_world_streaming_.open) close_dock_tab(19);
                        else open_world_streaming_studio(dock_split_mode_);
                    }},
                    {"HDRI Light Studio (360 Softbox)", "", false, true, win_hdri_studio_.open, false, [&]{
                        if (win_hdri_studio_.open) close_dock_tab(5);
                        else open_hdri_studio(true);
                    }},
                    {"Fracture Studio (.nfrac & Debug)", "", false, true, win_fracture_studio_.open, false, [&]{
                        if (win_fracture_studio_.open) close_dock_tab(6);
                        else open_fracture_studio(false);
                    }},
                    {"Grid Material Box Studio (PBR)", "", false, true, win_grid_box_studio_.open, false, [&]{
                        if (win_grid_box_studio_.open) close_dock_tab(7);
                        else open_grid_box_studio(false);
                    }},
                    {"", "", true},
                    {"Workspace: Default Studio",    "", false, true, active_workspace == WorkspacePreset::DefaultStudio,   false, [&]{ apply_workspace_preset(WorkspacePreset::DefaultStudio, world, cam); }},
                    {"Workspace: LookDev & Lighting","", false, true, active_workspace == WorkspacePreset::LookDevLighting, false, [&]{ apply_workspace_preset(WorkspacePreset::LookDevLighting, world, cam); }},
                    {"Workspace: Level Design (CAD)","", false, true, active_workspace == WorkspacePreset::LevelDesignCad,  false, [&]{ apply_workspace_preset(WorkspacePreset::LevelDesignCad, world, cam); }},
                    {"Workspace: Modeling (3D)",     "", false, true, active_workspace == WorkspacePreset::Modeling3D,      false, [&]{ apply_workspace_preset(WorkspacePreset::Modeling3D, world, cam); }},
                    {"Workspace: Audio & FX Sim",    "", false, true, active_workspace == WorkspacePreset::AudioFxSim,      false, [&]{ apply_workspace_preset(WorkspacePreset::AudioFxSim, world, cam); }},
                    {"", "", true},
                    {"Play in Fullscreen",   "",           false, true, play_fullscreen, false, [&]{
                        play_fullscreen = !play_fullscreen;
                        toast(play_fullscreen ? "Play Mode: Fullscreen (Standalone)" : "Play Mode: In Viewport (PIE)");
                    }},
                    {"Maximize Viewport",    "",           false, true, viewport_maximized, false, [&]{ viewport_maximized = !viewport_maximized; }},
                    {"Fullscreen Window",    "Alt+F / F11",false, false, false, false, [&]{ win_action = WindowAction::ToggleFullscreen; }},
                    {"Reset Default Layout", "",           false, false, false, false, [&]{
                        left_panel_open = true; right_panel_open = true; content_browser_open = true;
                        show_output_log = false; viewport_maximized = false; viewport_layout = ViewportLayout::Single;
                        dock_left_w = 276.0f; dock_right_w = 368.0f; dock_bottom_h = 248.0f;
                        toast("Reset Studio layout to default");
                    }},
                };
                break;
            case 6: // Help
                m = {
                    {"Command Palette...", "Ctrl+K", false, false, false, false, [&]{ cmd_palette_.open(); }},
                    {"Interactive Live Tutorials...", "Shift+F1", false, false, false, false, [&]{
                        tutorial_.open_launcher(std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "tutorials");
                        tutorial_courses_loaded_ = true;
                    }},
                    {"", "", true},
                    {"Keyboard Shortcuts...", "", false, false, false, false, [&]{ show_shortcuts_modal_ = true; }},
                    {"Open Output Log",       "", false, false, false, false, [&]{ content_browser_open = true; show_output_log = true; }},
                    {"", "", true},
                    {"About NOVA Studio 1.0", "", false, false, false, false, [&]{ show_about_modal_ = true; }},
                };
                break;
            }
            const f32 menu_x = top_menu_from_toolbar_ ? top_menu_toolbar_x_ : top_menu_x_[static_cast<usize>(open_top_menu_)];
            const f32 menu_y = top_menu_from_toolbar_ ? (tb_y + tb_h + 4.0f * sc) : (title_h + 2.0f * sc);
            render_dropdown(menu_x, menu_y, 215.0f, m, open_top_menu_, file_btn_hit);
        }

        // ---- C2. Play Mode Dropdown Popover (In Viewport [PIE] vs Fullscreen option!)
        if (show_play_menu_) {
            int pm_slot = 0;
            std::vector<MenuItemDef> pm = {
                {"Play in Viewport (PIE)",     "",   false, true, !play_fullscreen, false, [&]{
                    play_fullscreen = false;
                    toast("Play Mode set to: In Viewport (PIE)");
                }},
                {"Play Fullscreen",            "",   false, true, play_fullscreen, false, [&]{
                    play_fullscreen = true;
                    toast("Play Mode set to: Fullscreen");
                }},
                {"", "", true},
                {editor_mode ? "Start Play Now" : "Stop Play", "F5", false, false, false, false, [&]{
                    if (editor_mode) { exit_mesh_edit_mode(); enter_play_mode(); }
                    else { stop_play_mode(world); }
                }},
            };
            render_dropdown(play_menu_x_, top_h + 2.0f * sc, 210.0f, pm, pm_slot, play_menu_hit);
            if (pm_slot < 0) show_play_menu_ = false;
        }

        // ---- D. Clean FrostEd Viewport Dropdowns (0=View, 1=Filter, 2=Camera, 3=Capture, 4=Views)
        if (open_vp_menu_ >= 0 && open_vp_menu_ < 5) {
            std::vector<MenuItemDef> vm;
            const bool imax_on = camera_rig.pilot_camera && camera_rig.lens.dof_strength > 0.05f;
            switch (open_vp_menu_) {
            case 0: // View
                vm = {
                    {"Lit (PBR)",              "",    false, true, left_vp_shading_mode == 0u, false, [&]{ set_left_shading_mode(0u); }},
                    {"Lit + Wireframe",        "",    false, true, left_vp_shading_mode == 1u, false, [&]{ set_left_shading_mode(1u); }},
                    {"Hardware Wireframe",     "",    false, true, left_vp_shading_mode == 2u, false, [&]{ set_left_shading_mode(2u); }},
                    {"Clay (Real Lighting)",   "",    false, true, left_vp_shading_mode == 3u, false, [&]{ set_left_shading_mode(3u); }},
                    {"LookDev (3-Pt Studio)",  "",    false, true, left_vp_shading_mode == 4u, false, [&]{ set_left_shading_mode(4u); }},
                    {"", "", true},
                    {"PRISM Raster",           "F6",  false, true, render_mode_of(render_controls) == RenderMode::Raster, false, [&]{ set_render_mode(render_controls, RenderMode::Raster); }},
                    {"Hybrid Ray Tracing",     "F6",  false, true, render_mode_of(render_controls) == RenderMode::HybridRT, false, [&]{ set_render_mode(render_controls, RenderMode::HybridRT); }},
                    {"Pure Ray Tracing",       "",    false, true, render_mode_of(render_controls) == RenderMode::PureRT, false, [&]{ set_render_mode(render_controls, RenderMode::PureRT); }},
                    {"Path Tracing (Live)",    "F10", false, true, render_controls.path_tracing && render_controls.pt_denoise, false, [&]{ render_controls.ray_tracing = true; render_controls.path_tracing = true; render_controls.pt_denoise = true; render_controls.rt_debug_view = 0u; }},
                    {"Path Tracing (Raw Reference)", "Shift+F10", false, true, render_controls.path_tracing && !render_controls.pt_denoise, false, [&]{ render_controls.ray_tracing = true; render_controls.path_tracing = true; render_controls.pt_denoise = false; render_controls.rt_debug_view = 0u; toast("PATH TRACER: RAW REFERENCE (no denoiser, full bounces) - keep the camera still to converge"); }},
                    {"", "", true},
                    {"Final Combined Lit",     "F7",  false, true, render_controls.rt_debug_view == 0u, false, [&]{ render_controls.rt_debug_view = 0u; }},
                    {"Pure Ray-Traced GI",     "F7",  false, true, render_controls.rt_debug_view == 3u, false, [&]{ render_controls.ray_tracing = true; render_controls.rt_debug_view = 3u; }},
                    {"World Radiance Cache",   "F7",  false, true, render_controls.rt_debug_view == 4u, false, [&]{ render_controls.ray_tracing = true; render_controls.rt_debug_view = 4u; }},
                    {"Ray-Traced Shadows",     "F7",  false, true, render_controls.rt_debug_view == 1u, false, [&]{ render_controls.ray_tracing = true; render_controls.rt_debug_view = 1u; }},
                    {"Ray-Traced AO",          "F7",  false, true, render_controls.rt_debug_view == 2u, false, [&]{ render_controls.ray_tracing = true; render_controls.rt_debug_view = 2u; }},
                };
                if (world.dlss_supported()) {
                    vm.push_back({"", "", true});
                    const bool dlss_on = (render_controls.upscaler == renderer::Upscaler::DLSS);
                    vm.push_back({"AI Super Resolution", "", false, true, dlss_on, false, [&, dlss_on]{
                        render_controls.upscaler = dlss_on ? renderer::Upscaler::Off : renderer::Upscaler::DLSS;
                    }});
                }
                break;
            case 1: // Filter
                vm = {
                    {"Floor: Concrete",    "", false, true, floor_style() == 1, false, [&]{ toggle_floor_style(world, 1); }},
                    {"Floor: Wet Runway",  "", false, true, floor_style() == 2, false, [&]{ toggle_floor_style(world, 2); }},
                    {"Floor: Grid",        "", false, true, floor_style() == 0, false, [&]{ toggle_floor_style(world, 0); }},
                    {"Collision Wireframes",      "",   false, true, show_collider_debug, false, [&]{ show_collider_debug = !show_collider_debug; }},
                    {"Light Attenuation Ranges",  "",   false, true, show_light_debug, false, [&]{ show_light_debug = !show_light_debug; }},
                    {"3D Audio HRTF Zones",       "",   false, true, show_audio_debug, false, [&]{ show_audio_debug = !show_audio_debug; }},
                    {"3D Wind Vector Field",      "",   false, true, wind_env.show_wind_field, false, [&]{ wind_env.show_wind_field = !wind_env.show_wind_field; }},
                    {"Wind Oscilloscope Graph",   "",   false, true, wind_env.show_wind_graph, false, [&]{
                        wind_env.show_wind_graph = !wind_env.show_wind_graph;
                        if (wind_env.show_wind_graph && !win_wind_env_.open && !wind_env.show_wind_field) win_view_forces_.open = true;
                    }},
                    {"Camera Frustum Gizmos",     "",   false, true, show_camera_debug, false, [&]{ show_camera_debug = !show_camera_debug; }},
                    {"Editor Camera in 2D Views", "",   false, true, show_editor_cam_in_ortho, false, [&]{ show_editor_cam_in_ortho = !show_editor_cam_in_ortho; }},
                    {"", "", true},
                    {"Surface Contact Lock",      "",   false, true, surface_snap_enabled, false, [&]{
                        surface_snap_enabled = !surface_snap_enabled;
                        toast(surface_snap_enabled ? "Surface Contact Lock ON (Hold Alt to Bypass)" : "Surface Contact Lock OFF");
                    }},
                    {"3D Axis Orientation Gizmo", "",   false, true, show_axis_gizmo, false, [&]{ show_axis_gizmo = !show_axis_gizmo; }},
                    {"Selection Bounding Box",    "",   false, true, show_selection_box, false, [&]{ show_selection_box = !show_selection_box; }},
                    {"Snap to Grid",              "",   false, true, snap_enabled, false, [&]{ snap_enabled = !snap_enabled; }},
                    {"", "", true},
                    {"Player Collision System",   "F8", false, true, render_controls.player_collision, false, [&]{ render_controls.player_collision = !render_controls.player_collision; }},
                    {"VGEO Frustum Culling",      "",   false, true, render_controls.frustum_culling, false, [&]{ render_controls.frustum_culling = !render_controls.frustum_culling; }},
                    {"GPU Profiler Overlay",      "F3", false, true, show_gpu_profiler, false, [&]{ show_gpu_profiler = !show_gpu_profiler; }},
                };
                break;
            case 2: // Camera
                vm = {
                    {"Free Perspective",          "",  false, true, !camera_rig.pilot_camera, false, [&]{ camera_rig.exit_pilot(); }},
                    {"Cinema Camera Pilot",       "",  false, true, camera_rig.pilot_camera, false, [&]{ camera_rig.pilot_camera = true; sync_tab(InspectorTab::Camera); }},
                    {"", "", true},
                    {"Single Viewport (1x)",          "",  false, true, viewport_layout == ViewportLayout::Single, false, [&]{ viewport_layout = ViewportLayout::Single; }},
                    {"Dual 3D Viewport (Work + Cam)", "",  false, true, viewport_layout == ViewportLayout::DualCam, false, [&]{ viewport_layout = ViewportLayout::DualCam; }},
                    {"2-Split CAD Ortho (2x)",        "",  false, true, viewport_layout == ViewportLayout::Split2, false, [&]{ viewport_layout = ViewportLayout::Split2; }},
                    {"4-Quad CAD Ortho (4x)",         "",  false, true, viewport_layout == ViewportLayout::Quad4, false, [&]{ viewport_layout = ViewportLayout::Quad4; }},
                    {"", "", true},
                    {"Depth of Field + Autofocus",    "",  false, true, imax_on, false, [&, imax_on]{
                        if (!imax_on) {
                            camera_rig.pilot_camera = true;
                            camera_rig.lens.dof_strength = 0.78f;
                            camera_rig.lens.aperture_fstop = 1.8f;
                            camera_rig.auto_focus = true;
                            camera_rig.apply_in_play_mode = true;
                            toast("Depth of field on (f/1.8, autofocus)");
                        } else {
                            camera_rig.lens.dof_strength = 0.0f;
                            camera_rig.focus_pick_mode = false;
                            camera_rig.focus_point_locked = false;
                            toast("Depth of field off");
                        }
                    }},
                    {"Focus Picker Wand",         "",  false, true, camera_rig.focus_pick_mode, false, [&]{
                        camera_rig.focus_pick_mode = !camera_rig.focus_pick_mode;
                        camera_rig.pilot_camera = true;
                        if (camera_rig.lens.dof_strength < 0.08f) { camera_rig.lens.dof_strength = 0.78f; camera_rig.lens.aperture_fstop = 1.8f; }
                        toast(camera_rig.focus_pick_mode ? "Focus Wand ACTIVE — Click anywhere in 3D!" : "Focus Wand Off");
                    }},
                    {"Focus Selected Object",     "F", false, false, false, selected < 0, [&]{ if (selected >= 0) focus_entity(selected, &cam.position); }},
                    {"", "", true},
                    {"Spawn Cinema Camera Here",  "",  false, false, false, false, [&]{
                        const Vec3 fwd_c = math::normalize(cam.target - cam.position);
                        const f32 yaw_d = math::degrees(std::atan2(-fwd_c.x, -fwd_c.z));
                        const f32 pit_d = math::degrees(std::asin(std::clamp(fwd_c.y, -0.98f, 0.98f)));
                        spawn_cine_camera(world, cam.position + fwd_c * 3.5f, {pit_d, yaw_d, 0.0f});
                    }},
                };
                break;
            case 3: // Capture
                vm = {
                    {"Capture 4K RAW PNG + HDR",     "F12",       false, false, false, false, [&]{ raw_screenshot_req = true; raw_screenshot_deep16 = false; }},
                    {"Capture + 48-bit Deep RAW16",  "Shift+F12", false, false, false, false, [&]{ raw_screenshot_req = true; raw_screenshot_deep16 = true; }},
                    {"Compare With Reference",       "",          false, false, false, false, [&]{ reference_compare_req = true; }},
                    {"", "", true},
                    {stream_rec_active ? "Stop MP4 Recording" : "Start 60fps MP4 Recording", "F4", false, true, stream_rec_active, false, [&]{ stream_rec_toggle_req = true; }},
                    {"Open Captures Folder",         "",          false, false, false, false, [&]{ open_screenshots_req = true; }},
                };
                break;
            case 4: // Views (Blender-style angles & projection)
                vm = {
                    {"Front View",               "1",       false, true, view_axis_label == "Front", false, [&]{ blender_view_snap_req = 1; }},
                    {"Right View",               "3",       false, true, view_axis_label == "Right", false, [&]{ blender_view_snap_req = 3; }},
                    {"Top View",                 "7",       false, true, view_axis_label == "Top",   false, [&]{ blender_view_snap_req = 7; }},
                    {"", "", true},
                    {"Perspective / Orthographic", "5",     false, true, ortho_view_active, false, [&]{ blender_view_snap_req = 5; }},
                    {"Active Camera View",       "0",       false, true, piloted_camera_entity >= 0 || camera_rig.pilot_camera, false, [&]{ toggle_cam_view_req = true; }},
                    {"", "", true},
                    {"Frame Selected Object",    "F / .",   false, false, false, selected < 0, [&]{ if (selected >= 0) focus_entity(selected, &cam.position); }},
                };
                break;
            }
            render_dropdown(vp_menu_x_[static_cast<usize>(open_vp_menu_)], vp_menu_y_, 220.0f, vm, open_vp_menu_, vp_menu_hit);
        }

        // ---- D1. Toolbar snap value menus (UE presets). 0 = Move grid (m), 1 = Rotate (deg), 2 = Scale step
        if (open_snap_menu_ >= 0 && open_snap_menu_ < 3) {
            static constexpr std::array<f32, 9> kGrid  = {0.01f, 0.05f, 0.10f, 0.25f, 0.50f, 1.0f, 2.0f, 5.0f, 10.0f};
            static constexpr std::array<f32, 9> kAngle = {1.0f, 5.0f, 10.0f, 15.0f, 22.5f, 30.0f, 45.0f, 60.0f, 90.0f};
            static constexpr std::array<f32, 7> kScale = {0.01f, 0.0625f, 0.125f, 0.25f, 0.5f, 1.0f, 10.0f};
            static std::array<std::string, 9> labels;
            std::vector<MenuItemDef> sm;
            auto add_vals = [&](const auto& vals, f32& target, bool& enabled, const char* unit) {
                for (usize i = 0; i < vals.size(); ++i) {
                    labels[i] = std::format("{:g}{}", vals[i], unit);
                    const f32 v = vals[i];
                    sm.push_back({labels[i], "", false, true, std::abs(target - v) < 1e-5f, false,
                                  [&target, &enabled, v]{ target = v; enabled = true; }});
                }
            };
            if (open_snap_menu_ == 0) add_vals(kGrid, snap_step, snap_enabled, " m");
            else if (open_snap_menu_ == 1) add_vals(kAngle, rot_snap_deg, rot_snap_enabled, " deg");
            else add_vals(kScale, scale_snap_step, scale_snap_enabled, "");
            render_dropdown(snap_menu_x_, snap_menu_y_, 120.0f, sm, open_snap_menu_, snap_menu_hit_);
        }

        // ---- D1b. Independent Per-Pane Dual 3D Shading Mode Menu (0=Left Pane, 1=Right Pane)
        if (dual_shading_menu_pane_ == 0 || dual_shading_menu_pane_ == 1) {
            const bool is_left = (dual_shading_menu_pane_ == 0);
            const u8 cur_m = is_left ? left_vp_shading_mode : second_vp_shading_mode;
            auto set_pane_mode = [&, is_left](u8 m) {
                if (is_left) set_left_shading_mode(m);
                else second_vp_shading_mode = static_cast<u8>(m % 5u);
            };
            std::vector<MenuItemDef> dm = {
                {is_left ? "Left Pane Shading" : "Right Pane Shading", "", false, false, false, true, {}},
                {"", "", true},
                {"Scene Lit (Sky & Shadows)", "", false, true, cur_m == 0u, false, [=]{ set_pane_mode(0u); }},
                {"Lit + Wireframe",           "", false, true, cur_m == 1u, false, [=]{ set_pane_mode(1u); }},
                {"Hardware Wireframe",        "", false, true, cur_m == 2u, false, [=]{ set_pane_mode(2u); }},
                {"Clay (Real Lighting)",      "", false, true, cur_m == 3u, false, [=]{ set_pane_mode(3u); }},
                {"LookDev (3-Pt Studio)",     "", false, true, cur_m == 4u, false, [=]{ set_pane_mode(4u); }},
                {"", "", true},
                {"Swap Modes (Left <-> Right)", "", false, false, false, false, [&]{
                    const u8 old_l = left_vp_shading_mode;
                    set_left_shading_mode(second_vp_shading_mode);
                    second_vp_shading_mode = old_l;
                }},
            };
            if (is_left) {
                dm.push_back({"", "", true});
                dm.push_back({"PRISM Raster",        "F6",  false, true, render_mode_of(render_controls) == RenderMode::Raster,   false, [&]{ set_render_mode(render_controls, RenderMode::Raster); }});
                dm.push_back({"Hybrid Ray Tracing",  "F6",  false, true, render_mode_of(render_controls) == RenderMode::HybridRT, false, [&]{ set_render_mode(render_controls, RenderMode::HybridRT); }});
                dm.push_back({"Pure Ray Tracing",    "",    false, true, render_mode_of(render_controls) == RenderMode::PureRT,   false, [&]{ set_render_mode(render_controls, RenderMode::PureRT); }});
                dm.push_back({"Path Tracing (Live)", "F10", false, true, render_controls.path_tracing,                                  false, [&]{ render_controls.ray_tracing = true; render_controls.path_tracing = true; render_controls.pt_denoise = true; render_controls.rt_debug_view = 0u; }});
            }
            const f32 dmx = std::clamp(dual_shading_menu_x_, 4.0f * sc, std::max(4.0f * sc, W - 230.0f * sc));
            render_dropdown(dmx, dual_shading_menu_y_, 222.0f, dm, dual_shading_menu_pane_, dual_shading_menu_hit_);
        }

        // ---- D2. AAA RIGHT-CLICK CONTEXT MENU (Selected Object(s) or Empty Viewport Quick-Spawn!)
        if (show_ctx_menu_ && editor_mode) {
            const bool has_sel = (selected >= 0 && selected < static_cast<int>(entities.size()));
            const bool multi_sel = (multi_selected_.size() > 1u);
            std::string ctx_hdr_storage;
            std::vector<MenuItemDef> cm;
            if (has_sel) {
                auto& se = entities[static_cast<usize>(selected)];
                const bool locked_or_static = se.locked || se.is_static_village;
                ctx_hdr_storage = multi_sel
                    ? std::format("Selected: {} Objects", multi_selected_.size())
                    : se.name;
                cm.push_back({ctx_hdr_storage, "", false, false, false, true, {}});
                cm.push_back({"", "", true});
                cm.push_back({"Move Tool",              "W",      false, true, gizmo_mode == GizmoMode::Move,   false, [&]{ exit_mesh_edit_mode(); gizmo_mode = GizmoMode::Move; }});
                cm.push_back({"Rotate Tool",            "E",      false, true, gizmo_mode == GizmoMode::Rotate, false, [&]{ exit_mesh_edit_mode(); gizmo_mode = GizmoMode::Rotate; }});
                cm.push_back({"Scale Tool",             "R",      false, true, gizmo_mode == GizmoMode::Scale,  false, [&]{ exit_mesh_edit_mode(); gizmo_mode = GizmoMode::Scale; }});
                cm.push_back({"", "", true});
                cm.push_back({"Focus Camera",           "F",      false, false, false, false, [&]{ focus_entity(selected, &cam.position); }});
                cm.push_back({"Snap to Surface Below",  "End",    false, false, false, locked_or_static, [&]{ snap_selected_to_surface_below(world); }});
                cm.push_back({"Snap Position to Grid",  "",       false, false, false, locked_or_static, [&]{
                    push_undo();
                    const f32 stp = std::max(snap_step, 0.05f);
                    auto snap_one = [&](CraftEntity& en) {
                        if (en.locked) return;
                        en.position.x = std::round(en.position.x / stp) * stp;
                        en.position.y = std::round(en.position.y / stp) * stp;
                        en.position.z = std::round(en.position.z / stp) * stp;
                        sync_group_transform(en);
                    };
                    if (multi_selected_.size() > 1u) {
                        for (int idx : multi_selected_) if (idx >= 0 && idx < static_cast<int>(entities.size())) snap_one(entities[static_cast<usize>(idx)]);
                    } else {
                        snap_one(entities[static_cast<usize>(selected)]);
                    }
                    world.invalidate_contact_ao();
                    toast(std::format("Snapped to {:.2f}m grid", stp));
                }});
                if (multi_sel) {
                    cm.push_back({"Align Group on X",   "", false, false, false, false, [&]{ align_multi_selected(0, world); }});
                    cm.push_back({"Align Bases Flush (Y)", "", false, false, false, false, [&]{ align_multi_selected(1, world); }});
                    cm.push_back({"Align Group on Z",   "", false, false, false, false, [&]{ align_multi_selected(2, world); }});
                }
                cm.push_back({"Reset Rotation",         "",       false, false, false, locked_or_static, [&]{
                    push_undo();
                    entities[static_cast<usize>(selected)].rotation_deg = {0, 0, 0};
                    sync_group_transform(entities[static_cast<usize>(selected)]);
                    world.invalidate_contact_ao();
                }});
                cm.push_back({"Reset Scale (1, 1, 1)",  "",       false, false, false, locked_or_static, [&]{
                    push_undo();
                    entities[static_cast<usize>(selected)].scale = {1, 1, 1};
                    sync_group_transform(entities[static_cast<usize>(selected)]);
                    world.invalidate_contact_ao();
                }});
                cm.push_back({"", "", true});
                if (se.kind == EntityKind::CineCamera) {
                    cm.push_back({piloted_camera_entity == selected ? "Exit Camera Pilot" : "Pilot This Camera", "", false, true, piloted_camera_entity == selected, false, [&]{
                        piloted_camera_entity = (piloted_camera_entity == selected) ? -1 : selected;
                    }});
                } else if (se.kind == EntityKind::PointLight) {
                    cm.push_back({"Cast RT Soft Shadows", "", false, true, se.light->shadows, false, [&]{
                        push_undo();
                        entities[static_cast<usize>(selected)].light->shadows = !entities[static_cast<usize>(selected)].light->shadows;
                    }});
                } else if (se.kind == EntityKind::PlayerPawn) {
                    cm.push_back({"Set Active Player Spawn", "", false, true, se.pawn->active_spawn, false, [&]{
                        for (auto& o : entities) if (o.kind == EntityKind::PlayerPawn) o.pawn->active_spawn = false;
                        entities[static_cast<usize>(selected)].pawn->active_spawn = true;
                        toast("Active Player Start set: " + entities[static_cast<usize>(selected)].name);
                    }});
                }
                cm.push_back({"Duplicate",              "Ctrl+D", false, false, false, locked_or_static, [&]{
                    duplicate_selected_entities(world);
                }});
                cm.push_back({"Save as Smart Actor (.prefab)", "", false, false, false, se.is_static_village, [&]{
                    (void)save_selected_as_smart_actor(world);
                }});
                if (se.poly_mesh.has_value()) {
                    cm.push_back({"Edit 3D Mesh (Modeler)", "Tab", false, false, false, false, [&]{ sync_tab(InspectorTab::Model); }});
                }
                cm.push_back({solo_active_ ? "Exit Isolate / Solo" : "Isolate / Solo", "I", false, true, solo_active_, false, [&]{ solo_selected(world); }});
                cm.push_back({se.visible ? "Hide Object" : "Show Object", "H", false, false, false, false, [&]{
                    if (multi_selected_.size() > 1u) {
                        for (int idx : multi_selected_) toggle_entity_visible(idx, world);
                    } else {
                        toggle_entity_visible(selected, world);
                    }
                }});
                cm.push_back({se.locked ? "Unlock Transform" : "Lock Transform", "L", false, true, se.locked, false, [&]{
                    auto& t = entities[static_cast<usize>(selected)];
                    t.locked = !t.locked;
                    toast((t.locked ? "Locked: " : "Unlocked: ") + t.name);
                }});
                cm.push_back({"Player Collision",       "C",      false, true, se.has_collider, false, [&]{ toggle_entity_collider(selected); }});
                cm.push_back({"Surface Contact Lock",   "",       false, true, surface_snap_enabled, false, [&]{ surface_snap_enabled = !surface_snap_enabled; }});
                cm.push_back({"", "", true});
                cm.push_back({multi_sel ? "Delete Selected Group" : "Delete Object", "Del", false, false, false, locked_or_static, [&]{
                    if (multi_selected_.size() > 1u) {
                        std::vector<int> ids(multi_selected_.begin(), multi_selected_.end());
                        std::sort(ids.begin(), ids.end(), std::greater<int>());
                        for (int idx : ids) if (idx >= 0 && idx < static_cast<int>(entities.size())) delete_entity(idx, world);
                        clear_multi_select();
                    } else if (selected >= 0 && selected < static_cast<int>(entities.size())) {
                        delete_entity(selected, world);
                        clear_multi_select();
                    }
                }});
            } else {
                // Empty space Right-Click -> Quick Level-Design Spawn & Viewport Actions!
                cm = {
                    {"Level Design — Quick Spawn", "", false, false, false, true, {}},
                    {"", "", true},
                    {"Smart Actor: Explosive Barrel", "", false, false, false, false, [&]{
                        spawn_starter_smart_actor(SmartActorRole::ExplosiveBarrel, ctx_spawn_world_, 0.0f, world);
                    }},
                    {"Smart Actor: Interactive Door [E]", "", false, false, false, false, [&]{
                        spawn_starter_smart_actor(SmartActorRole::InteractiveDoor, ctx_spawn_world_, 0.0f, world);
                    }},
                    {"Smart Actor: Tactical Cover (AI+Vault)", "", false, false, false, false, [&]{
                        spawn_starter_smart_actor(SmartActorRole::TacticalCover, ctx_spawn_world_, 0.0f, world);
                    }},
                    {"Smart Actor: Security Turret", "", false, false, false, false, [&]{
                        spawn_starter_smart_actor(SmartActorRole::SecurityTurret, ctx_spawn_world_, 0.0f, world);
                    }},
                    {"Smart Actor: Keypad Switch [E]", "", false, false, false, false, [&]{
                        spawn_starter_smart_actor(SmartActorRole::KeypadSwitch, ctx_spawn_world_, 0.0f, world);
                    }},
                    {"Smart Actor: Trigger Zone", "", false, false, false, false, [&]{
                        spawn_starter_smart_actor(SmartActorRole::TriggerZone, ctx_spawn_world_, 0.0f, world);
                    }},
                    {"Smart Actor: Enemy Guard (AI)", "", false, false, false, false, [&]{
                        spawn_starter_smart_actor(SmartActorRole::EnemyGuard, ctx_spawn_world_, 0.0f, world);
                    }},
                    {"Smart Actor: Medkit Pickup (+HP)", "", false, false, false, false, [&]{
                        spawn_starter_smart_actor(SmartActorRole::MedkitPickup, ctx_spawn_world_, 0.0f, world);
                    }},
                    {"Smart Actor: Elevator Lift", "", false, false, false, false, [&]{
                        spawn_starter_smart_actor(SmartActorRole::ElevatorPlatform, ctx_spawn_world_, 0.0f, world);
                    }},
                    {"Spawn Tactical Demo Set-Piece (All)", "", false, false, false, false, [&]{
                        spawn_tactical_demo_setpiece(ctx_spawn_world_, world);
                    }},
                    {"", "", true},
                    {"Spawn PBR Cube Here",        "", false, false, false, false, [&]{
                        if (!prefabs_.empty()) {
                            push_undo();
                            const auto& pf = prefabs_[std::min<usize>(1u, prefabs_.size() - 1u)];
                            CraftEntity e;
                            e.name = std::format("Cube_{:02d}", entities.size() + 1);
                            e.kind = EntityKind::Mesh;
                            e.mesh = m_crate_;
                            e.material = pf.material;
                            e.position = ctx_spawn_world_ + Vec3{0.0f, 0.425f, 0.0f};
                            e.half_extents = {0.425f, 0.425f, 0.425f};
                            e.casts_shadow = true;
                            e.has_collider = true;
                            entities.push_back(std::move(e));
                            select_single(static_cast<int>(entities.size()) - 1);
                            sync_tab(InspectorTab::Object);
                            world.invalidate_contact_ao();
                            toast("Spawned PBR Cube");
                        }
                    }},
                    {"Spawn PBR Sphere Here",      "", false, false, false, false, [&]{
                        push_undo();
                        CraftEntity e;
                        e.name = std::format("Sphere_{:02d}", entities.size() + 1);
                        e.kind = EntityKind::Mesh;
                        e.mesh = m_test_sphere_;
                        e.material = mats_.stone_wall;
                        e.position = ctx_spawn_world_ + Vec3{0.0f, 0.45f, 0.0f};
                        e.half_extents = {0.45f, 0.45f, 0.45f};
                        e.casts_shadow = true;
                        e.has_collider = true;
                        entities.push_back(std::move(e));
                        select_single(static_cast<int>(entities.size()) - 1);
                        sync_tab(InspectorTab::Object);
                        world.invalidate_contact_ao();
                        toast("Spawned PBR Sphere");
                    }},
                    {"Spawn PBR Wall Block Here",  "", false, false, false, false, [&]{
                        push_undo();
                        CraftEntity e;
                        e.name = std::format("Wall_{:02d}", entities.size() + 1);
                        e.kind = EntityKind::Mesh;
                        e.mesh = m_wall_blk_;
                        e.material = mats_.stone_wall;
                        e.position = ctx_spawn_world_ + Vec3{0.0f, 0.60f, 0.0f};
                        e.half_extents = {0.90f, 0.60f, 0.325f};
                        e.casts_shadow = true;
                        e.has_collider = true;
                        entities.push_back(std::move(e));
                        select_single(static_cast<int>(entities.size()) - 1);
                        sync_tab(InspectorTab::Object);
                        world.invalidate_contact_ao();
                        toast("Spawned Wall Block");
                    }},
                    {"Spawn Point Light Here",     "", false, false, false, false, [&]{
                        spawn_point_light(world, ctx_spawn_world_ + Vec3{0.0f, 2.2f, 0.0f});
                    }},
                    {"Spawn Cinema Camera Here",   "", false, false, false, false, [&]{
                        const Vec3 fwd_c = math::normalize(cam.target - cam.position);
                        const f32 yaw_d = math::degrees(std::atan2(-fwd_c.x, -fwd_c.z));
                        const f32 pit_d = math::degrees(std::asin(std::clamp(fwd_c.y, -0.98f, 0.98f)));
                        spawn_cine_camera(world, ctx_spawn_world_ + Vec3{0.0f, 1.6f, 0.0f}, {pit_d, yaw_d, 0.0f});
                    }},
                    {"Spawn Player Start Here",    "", false, false, false, false, [&]{
                        spawn_player_pawn(world, ctx_spawn_world_);
                    }},
                    {"", "", true},
                    {"Show All Hidden Objects",    "Alt+H", false, false, false, false, [&]{ show_all_entities(world); }},
                    {"Surface Contact Lock",       "",      false, true, surface_snap_enabled, false, [&]{ surface_snap_enabled = !surface_snap_enabled; }},
                };
            }
            int ctx_slot = 0;
            render_dropdown(ctx_menu_pos_.x, ctx_menu_pos_.y, 232.0f, cm, ctx_slot, ctx_opened_this_frame_);
            if (ctx_slot < 0) show_ctx_menu_ = false;
        }

        // ---- D2. Chrome [+] New Tab Quick-Open Popover (Dock any Studio window side-by-side or full tab!)
        if (show_tab_plus_menu_) {
            std::vector<MenuItemDef> tm = {
                {"3D Asset & Material Studio", "Ctrl+2", false, true, win_mat_graph_.open && win_mat_graph_.docked, false, [&]{
                    ensure_mat_graph_initialized();
                    dock_window_as_tab(2, dock_split_mode_);
                }},
                {"NOVA RigForge",              "Ctrl+3", false, true, win_rig_studio_.open && win_rig_studio_.docked, false, [&]{
                    ensure_rig_studio_init();
                    dock_window_as_tab(3, dock_split_mode_);
                }},
                {"HDRI Light Studio (360)",    "",       false, true, win_hdri_studio_.open && win_hdri_studio_.docked, false, [&]{
                    open_hdri_studio(dock_split_mode_);
                }},
                {"Pawn Blueprint Studio",      "",       false, true, win_pawn_studio_.open && win_pawn_studio_.docked, false, [&]{
                    open_pawn_studio(dock_split_mode_);
                }},
                {"Game UI Studio (HTML/HUD)",  "",       false, true, win_game_ui_studio_.open && win_game_ui_studio_.docked, false, [&]{
                    open_game_ui_studio(dock_split_mode_);
                }},
                {"Explosion Studio (3D Fluid)", "",      false, true, win_explosion_studio_.open && win_explosion_studio_.docked, false, [&]{
                    open_explosion_studio(dock_split_mode_);
                }},
                {"Level Wiring",               "",       false, true, win_level_wiring_.open && win_level_wiring_.docked, false, [&]{
                    open_level_wiring(dock_split_mode_);
                }},
                {"Profiler & Logic Debugger",  "",       false, true, win_profiler_debugger_.open && win_profiler_debugger_.docked, false, [&]{
                    open_profiler_debugger(dock_split_mode_);
                }},
                {"Particle FX Studio (.fx)",   "",       false, true, win_particle_fx_studio_.open && win_particle_fx_studio_.docked, false, [&]{
                    open_particle_fx_studio(dock_split_mode_);
                }},
                {"Cutscene Sequencer",         "",       false, true, win_cutscene_sequencer_.open && win_cutscene_sequencer_.docked, false, [&]{
                    open_cutscene_sequencer(dock_split_mode_);
                }},
                {"Localization Studio",        "",       false, true, win_localization_studio_.open && win_localization_studio_.docked, false, [&]{
                    open_localization_studio(dock_split_mode_);
                }},
                {"World Streaming & Budget",   "",       false, true, win_world_streaming_.open && win_world_streaming_.docked, false, [&]{
                    open_world_streaming_studio(dock_split_mode_);
                }},
                {"Actor Studio",               "",       false, true, win_actor_studio_.open && win_actor_studio_.docked, false, [&]{
                    dock_window_as_tab(9, dock_split_mode_);
                }},
                {"Smart Retopology",           "",       false, true, win_retopo_.open && win_retopo_.docked, false, [&]{
                    open_retopo_window();
                    dock_window_as_tab(8, dock_split_mode_);
                }},
                {"AI NavMesh Settings",        "",       false, true, win_navmesh_.open && win_navmesh_.docked, false, [&]{
                    dock_window_as_tab(10, dock_split_mode_);
                }},
                {"Export Standalone Game",     "",       false, true, win_export_game_.open && win_export_game_.docked, false, [&]{
                    dock_window_as_tab(11, dock_split_mode_);
                }},
                {"Wind & Environment Studio",  "",       false, true, win_wind_env_.open && win_wind_env_.docked, false, [&]{
                    dock_window_as_tab(0, dock_split_mode_);
                }},
                {"View / Forces Overlay",      "",       false, true, win_view_forces_.open && win_view_forces_.docked, false, [&]{
                    dock_window_as_tab(1, dock_split_mode_);
                }},
                {"", "", true},
                {"Isolate Active Tab",         "",       false, true, dock_tab_isolated_, active_dock_tab_ < 0, [&]{
                    toggle_dock_tab_isolate();
                }},
                {"Side-by-Side Split View",    "",       false, true, dock_split_mode_, false, [&]{
                    dock_split_mode_ = !dock_split_mode_;
                    toast(dock_split_mode_ ? "Side-by-Side Split: ON" : "Full Chrome Tab Mode: ON");
                }},
                {"Return to 3D Viewport Only", "Ctrl+1", false, false, false, false, [&]{
                    active_dock_tab_ = -1;
                }},
            };
            int tp_slot = 0;
            render_dropdown(tab_plus_pos_.x, tab_plus_pos_.y, 224.0f, tm, tp_slot, tab_plus_opened_this_frame_);
            if (tp_slot < 0) show_tab_plus_menu_ = false;
        }

        // ---- D3. Top Toolbar Overflow Studio Tools Popover ([+N v] when window width is narrower)
        if (show_tools_overflow_menu_) {
            std::vector<MenuItemDef> all_ov = {
                {"Game UI Studio (HTML / HUD / Notify)",   "", false, true, win_game_ui_studio_.open,    false, [&]{ if (win_game_ui_studio_.open) close_dock_tab(12); else open_game_ui_studio(false); }},
                {"PBR Material Graph (Float)",             "", false, true, win_mat_graph_.open,         false, [&]{ if (win_mat_graph_.open) win_mat_graph_.open = false; else open_material_graph_for_selected(&world); }},
                {"Smart Rig Studio (Float)",               "", false, true, win_rig_studio_.open,        false, [&]{ if (win_rig_studio_.open) win_rig_studio_.open = false; else open_rig_studio(); }},
                {"Smart Retarget Studio (A <-> T Pose)",   "", false, true, win_pawn_studio_.open && pawn_ui_.active_tab == 6, false, [&]{ open_smart_retarget_studio(true); }},
                {"Particle FX Studio (.nova.fx.json)",     "", false, true, win_particle_fx_studio_.open,false, [&]{ if (win_particle_fx_studio_.open) close_dock_tab(16); else open_particle_fx_studio(dock_split_mode_); }},
                {"Explosion Studio (3D GPU Fluid & Blast)","", false, true, win_explosion_studio_.open,  false, [&]{ if (win_explosion_studio_.open) close_dock_tab(13); else open_explosion_studio(false); }},
                {"Fracture Studio (.nfrac & Debug)",       "", false, true, win_fracture_studio_.open,   false, [&]{ if (win_fracture_studio_.open) close_dock_tab(6); else open_fracture_studio(false); }},
                {"Cutscene Sequencer (.nova.cutscene.json)","",false, true, win_cutscene_sequencer_.open,false, [&]{ if (win_cutscene_sequencer_.open) close_dock_tab(17); else open_cutscene_sequencer(dock_split_mode_); }},
                {"Level Wiring (Event Wiring Graph)",      "", false, true, win_level_wiring_.open,      false, [&]{ if (win_level_wiring_.open) close_dock_tab(14); else open_level_wiring(false); }},
                {"Grid Material Box Studio (PBR)",         "", false, true, win_grid_box_studio_.open,   false, [&]{ if (win_grid_box_studio_.open) close_dock_tab(7); else open_grid_box_studio(false); }},
                {"World Env & Wind (Float)",               "", false, true, win_wind_env_.open,          false, [&]{
                    win_wind_env_.open = !win_wind_env_.open;
                    if (win_wind_env_.open) { win_wind_env_.minimized = false; win_wind_env_.z_order = ++floating_z_counter_; }
                }},
                {"View / Forces (Float)",                  "", false, true, win_view_forces_.open,       false, [&]{
                    win_view_forces_.open = !win_view_forces_.open;
                    if (win_view_forces_.open) { win_view_forces_.minimized = false; win_view_forces_.z_order = ++floating_z_counter_; }
                }},
                {"World Partition & Streaming (LOD/Occ)",  "", false, true, win_world_streaming_.open,   false, [&]{ if (win_world_streaming_.open) close_dock_tab(19); else open_world_streaming_studio(dock_split_mode_); }},
                {"Localization Studio (.nova.loc.json)",   "", false, true, win_localization_studio_.open,false,[&]{ if (win_localization_studio_.open) close_dock_tab(18); else open_localization_studio(dock_split_mode_); }},
                {"Pawn Blueprint Studio (TPS/FPS)",        "", false, true, win_pawn_studio_.open,       false, [&]{ if (win_pawn_studio_.open) close_dock_tab(4); else open_pawn_studio(dock_split_mode_); }},
                {"Profiler & Logic Debugger (CPU/GPU/BP)", "", false, true, win_profiler_debugger_.open, false, [&]{ if (win_profiler_debugger_.open) close_dock_tab(15); else open_profiler_debugger(dock_split_mode_); }},
            };
            const usize first_ov = static_cast<usize>(std::clamp(tools_overflow_first_idx_, 0, static_cast<int>(all_ov.size())));
            std::vector<MenuItemDef> ov_items(all_ov.begin() + static_cast<ptrdiff_t>(first_ov), all_ov.end());
            int ov_slot = 0;
            render_dropdown(tools_overflow_pos_.x, tools_overflow_pos_.y, 244.0f, ov_items, ov_slot, tools_overflow_opened_this_frame_);
            tools_overflow_opened_this_frame_ = false;
            if (ov_slot < 0) show_tools_overflow_menu_ = false;
        }
        if (qtool_hover_tip_ && !show_tools_overflow_menu_ && open_top_menu_ < 0) {
            const f32 tip_fs = 10.5f * sc;
            const f32 tip_w = ui.measure_text(qtool_hover_tip_, tip_fs) + 14.0f * sc;
            const f32 tip_h = 20.0f * sc;
            const f32 tip_x = std::clamp(qtool_hover_pos_.x - tip_w * 0.5f, 8.0f * sc, W - tip_w - 8.0f * sc);
            const f32 tip_y = qtool_hover_pos_.y;
            ui.rect_rounded(tip_x, tip_y, tip_w, tip_h, 5.0f * sc, col_card, qtool_hover_col_, 1.0f * sc);
            ui.text(tip_x + 7.0f * sc, tip_y + (tip_h - tip_fs) * 0.5f, qtool_hover_tip_, tip_fs, col_text);
        }

        // ---- E. Keyboard Shortcuts Modal & About Modal
        if (show_shortcuts_modal_ || show_about_modal_) {
            ui.rect(0.0f, 0.0f, W, H, theme.scrim);
            const f32 mw = show_shortcuts_modal_ ? 520.0f * sc : 440.0f * sc;
            const f32 mh = show_shortcuts_modal_ ? 390.0f * sc : 220.0f * sc;
            const f32 mx0 = (W - mw) * 0.5f, my0 = (H - mh) * 0.5f;
            uictx.panel_frame(mx0, my0, mw, mh, true);
            if (show_shortcuts_modal_) {
                ui.text(mx0 + 22.0f * sc, my0 + 18.0f * sc, "NOVA Studio 1.0 — Keyboard Shortcuts", 16.0f * sc, col_text);
                ui.rect(mx0 + 20.0f * sc, my0 + 44.0f * sc, mw - 40.0f * sc, 1.0f * sc, col_border);
                constexpr std::array<std::pair<const char*, const char*>, 12> kKeys = {{
                    {"RMB + WASD / QE",  "Fly Camera in 3D Viewport (Wheel = Speed)"},
                    {"Alt + RMB / MMB",  "Orbit Selected Object / Pan Camera"},
                    {"W / E / R",        "Move / Rotate / Scale Transform Gizmo"},
                    {"F  /  H  /  Del",  "Focus / Hide / Delete Selected Object"},
                    {"Ctrl+Z / Ctrl+Y",  "Undo / Redo Edit History"},
                    {"Ctrl+Space",       "Toggle Content Browser Bottom Dock"},
                    {"F2  /  Alt+Left",  "Rename Asset / Navigate Back in Browser"},
                    {"Tab  /  F5",       "3D Mesh Modeler / Enter Play Mode"},
                    {"F6  /  F7  /  F10","Toggle Hybrid RT / Debug Views / Path Tracing"},
                    {"F3  /  F8  /  F9", "GPU Profiler / Player Collision / MegaLights"},
                    {"F4  /  F12",       "Record 60fps MP4 / Capture 4K RAW HDR"},
                    {"Alt+F / F11",      "Fullscreen Window"},
                }};
                f32 ky = my0 + 54.0f * sc;
                for (const auto& [k, desc] : kKeys) {
                    ui.text(mx0 + 24.0f * sc, ky, k, 12.0f * sc, renderer::kNovaStudioTheme.accent_text);
                    ui.text(mx0 + 172.0f * sc, ky, desc, 12.0f * sc, col_muted);
                    ky += 23.0f * sc;
                }
            } else {
                ui.draw_nova_logo(mx0 + 22.0f * sc, my0 + 20.0f * sc, 36.0f * sc);
                ui.text(mx0 + 68.0f * sc, my0 + 22.0f * sc, "NOVA Studio 1.0", 18.0f * sc, col_text);
                ui.text(mx0 + 68.0f * sc, my0 + 44.0f * sc, "NOVA-LuminaRT C++23 / Vulkan 1.3 Engine", 12.5f * sc, renderer::kNovaStudioTheme.accent_text);
                ui.rect(mx0 + 22.0f * sc, my0 + 72.0f * sc, mw - 44.0f * sc, 1.0f * sc, col_border);
                ui.text(mx0 + 24.0f * sc, my0 + 84.0f * sc, "Hybrid Ray Tracing, Real-Time Path Tracing, AquaRT Water,", 12.0f * sc, col_muted);
                ui.text(mx0 + 24.0f * sc, my0 + 104.0f * sc, "Cinematic depth of field, spatial audio (FDN + HRTF),", 12.0f * sc, col_muted);
                ui.text(mx0 + 24.0f * sc, my0 + 124.0f * sc, "and Zero-Stall Async Asset VFS with LRU GPU Thumbnails.", 12.0f * sc, col_muted);
            }
            const f32 bw = 96.0f * sc, bh = 30.0f * sc;
            if (cta(mx0 + mw - bw - 20.0f * sc, my0 + mh - bh - 16.0f * sc, bw, bh, "Close", col_accent, 12.5f) ||
                input.was_pressed(platform::Key::Escape)) {
                show_shortcuts_modal_ = false;
                show_about_modal_ = false;
            }
        }

        if (rose_active_) {
            draw_rose_showcase_hud(ui, world, input, W, H, sc, mx, my, lmb_press, lmb_down);
        }

        // ---- LIVE INTERACTIVE TUTORIAL SPOTLIGHT & COACHMARK SYSTEM (Editor-only; never conflicts with Play Mode!) ----
        const bool shift_down_tut = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
        if (editor_mode && shift_down_tut && input.was_pressed(platform::Key::F1)) {
            if (tutorial_.is_launcher_open()) {
                tutorial_.close_launcher();
            } else {
                tutorial_.open_launcher(std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "tutorials");
                tutorial_courses_loaded_ = true;
            }
        }
        if (!editor_mode) {
            // Never trap Play Mode input with the tutorial launcher modal.
            if (tutorial_.is_launcher_open()) tutorial_.close_launcher();
        }
        if ((editor_mode && (tutorial_.is_launcher_open() || tutorial_.is_active())) ||
            (!editor_mode && tutorial_.is_active() && !play_mouse_captured)) {
            nova::studio::TutorialSnapshot tsnap{};
            tsnap.entity_count = entities.size();
            tsnap.selected_index = selected;
            if (selected >= 0 && selected < static_cast<int>(entities.size())) {
                tsnap.selected_pos = entities[static_cast<usize>(selected)].position;
            }
            tsnap.in_play_mode = !editor_mode;
            tsnap.dual_viewport_on = (viewport_layout == ViewportLayout::DualCam);
            tsnap.render_mode_id = render_controls.path_tracing ? 2 : (render_controls.ray_tracing ? 1 : 0);
            if (tutorial_.update_and_draw(ui, tsnap, W, H, sc, mx, my, lmb_press,
                                          input.was_pressed(platform::Key::Escape), dt)) {
                pointer_over_ui_ = true;
            }
        }

        // ---- NOVA COMMAND PALETTE (Ctrl+K — Instant Search & Action Launcher, Editor-only!) ----
        const bool ctrl_down_pal = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
        if (editor_mode && ctrl_down_pal && input.was_pressed(platform::Key::K)) {
            cmd_palette_.toggle();
        }
        if (!editor_mode && cmd_palette_.is_open()) {
            cmd_palette_.close();
        }
        if (editor_mode && cmd_palette_.is_open()) {
            const Vec3 fwd_p = math::normalize(cam.target - cam.position);
            auto ahead_ground = [&](f32 dist, f32 y_off = 0.0f) -> Vec3 {
                Vec3 p = cam.position + Vec3{fwd_p.x, 0.0f, fwd_p.z} * dist;
                p.y = (has_terrain_ground() ? ground_height_at(p.x, p.z) : 0.0f) + y_off;
                return p;
            };
            std::vector<nova::studio::PaletteCommand> cmds = {
                {"Open Pawn Studio (Character & Blueprint)", "Studio", "main character player pawn hero", "", [&]{ open_pawn_studio(true); }},
                {"Open Animation State Graph & 2D BlendSpace", "Anim", "animbp state machine blendspace motion", "", [&]{ open_pawn_studio(true); pawn_ui_.active_tab = 4; }},
                {"Open 3D Pose Editor (Control Rig + Onion Skin)", "Anim", "control rig ik fk keyframe pose", "", [&]{ start_pose_editor(); }},
                {"Open Material Graph Studio", "Studio", "pbr shader texture node graph", "", [&]{ open_material_graph_for_selected(&world); }},
                {"Open Game UI Studio (HTML / HUD / Notifications)", "Studio", "html css ui hud menu notify marker png", "", [&]{ open_game_ui_studio(false); }},
                {"Open Explosion Studio (3D GPU Fluid & Blast)", "Studio", "explosion fire smoke blast tnt bomb barrel fluid", "", [&]{ open_explosion_studio(false); }},
                {"Open 360 HDRI Lighting Studio", "Studio", "sky environment ibl sun lighting", "", [&]{ open_hdri_studio(true); }},
                {"Import 3D Model (.glb / .fbx / .obj)", "Create", "load mesh asset gltf", "", [&]{ spawn_model_files(open_model_files_dialog()); }},
                {"Spawn Player Pawn (Main Character)", "Create", "hero character tps fps start", "", [&]{ spawn_player_pawn(world, ahead_ground(4.5f), math::degrees(std::atan2(-fwd_p.x, -fwd_p.z))); }},
                {"Spawn Cinema Camera", "Create", "cine cam lens dof shot", "", [&]{ spawn_cine_camera(world, cam.position + fwd_p * 4.5f, {math::degrees(std::asin(std::clamp(fwd_p.y, -0.98f, 0.98f))), math::degrees(std::atan2(-fwd_p.x, -fwd_p.z)), 0.0f}); }},
                {"Spawn Point Light", "Create", "lamp bulb glow lighting", "", [&]{ spawn_point_light(world, ahead_ground(5.0f, 1.8f)); }},
                {"Spawn Kinetic Particle Emitter", "Physics", "particles emitter cone pyramid sim", "", [&]{ spawn_particle_emitter_pro(world, ahead_ground(5.0f)); }},
                {"Spawn Disintegration FX (Sand Dissolve)", "Physics", "dissolve sand logo grains", "", [&]{ spawn_disintegrator(world, ahead_ground(5.0f), "NOVA"); }},
                {"Spawn AquaRT Water Surface", "Physics", "ocean wave fluid water", "", [&]{ spawn_water(world, ahead_ground(7.5f, 0.06f)); }},
                {"Spawn Verlet Cloth Banner", "Physics", "fabric flag cloth wind", "", [&]{ spawn_cloth(world, ahead_ground(4.8f, 1.85f)); }},
                {"Spawn Destructible Fracture Wall", "Physics", "voronoi smash break debris", "", [&]{ spawn_destructible_wall(world, ahead_ground(5.2f)); }},
                {"Spawn Sculptable Terrain", "Create", "landscape ground hill sculpt", "", [&]{ spawn_terrain(world, {0.0f, -0.35f, -10.0f}, 18.0f, 0.032f, 42.0f + static_cast<f32>(entities.size()) * 7.0f, true); }},
                {"Toggle Dual 3D Viewport (Work + Camera Preview)", "Viewport", "split second camera preview blender", "", [&]{ viewport_layout = (viewport_layout == ViewportLayout::DualCam) ? ViewportLayout::Single : ViewportLayout::DualCam; }},
                {"Toggle Perspective / Orthographic", "Viewport", "ortho persp projection numpad 5", "5", [&]{ blender_view_snap_req = 5; }},
                {"Snap to Front View", "Viewport", "front angle numpad 1", "1", [&]{ blender_view_snap_req = 1; }},
                {"Snap to Right View", "Viewport", "right side angle numpad 3", "3", [&]{ blender_view_snap_req = 3; }},
                {"Snap to Top View", "Viewport", "top down plan numpad 7", "7", [&]{ blender_view_snap_req = 7; }},
                {"Switch to Hybrid Ray Tracing", "Render", "rt shadows gi reflections", "F6", [&]{ render_controls.ray_tracing = true; render_controls.path_tracing = false; }},
                {"Switch to Live Path Tracing", "Render", "pt reference denoiser unbiased", "F10", [&]{ render_controls.ray_tracing = true; render_controls.path_tracing = true; render_controls.pt_denoise = true; }},
                {"Switch to Fast Raster Mode", "Render", "raster no rt performance", "F6", [&]{ render_controls.ray_tracing = false; render_controls.path_tracing = false; }},
                {"Open Interactive Live Tutorials", "Learn", "guide help spotlight coachmark", "Shift+F1", [&]{ tutorial_.open_launcher(std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "tutorials"); tutorial_courses_loaded_ = true; }},
                {"Start Live Play Mode", "Studio", "game test run play", "F5", [&]{ exit_mesh_edit_mode(); enter_play_mode(); }},
                {"Save Active Scene", "Studio", "save project json", "Ctrl+S", [&]{ (void)save_active_scene(); }},
                {"Reset Default Studio Layout", "Viewport", "restore panels dock layout", "", [&]{
                    left_panel_open = true; right_panel_open = true; content_browser_open = true;
                    viewport_maximized = false; viewport_layout = ViewportLayout::Single;
                    dock_left_w = 276.0f; dock_right_w = 368.0f; dock_bottom_h = 248.0f;
                    toast("Reset Studio layout to default");
                }},
            };
            if (cmd_palette_.update_and_draw(ui, input, cmds, W, H, sc, mx, my, lmb_press, dt)) {
                pointer_over_ui_ = true;
            }
        }

        if (win_action == WindowAction::Close && has_unsaved_changes() && !show_exit_dialog_) {
            request_close_confirmation();
            win_action = WindowAction::None;
        }
        if (show_exit_dialog_) win_action = draw_exit_confirmation(ui, world, W, H, sc, mx, my, lmb_press);
        return win_action;
    }

    [[nodiscard]] bool pointer_over_ui() const noexcept { return pointer_over_ui_; }
