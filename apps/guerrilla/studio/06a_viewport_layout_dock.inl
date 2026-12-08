    // Outliner drag-to-parent (step 3.4b): drag a row onto another row to parent it there,
    // onto empty list space to unparent it.
    int outliner_drag_src_ = -1;
    Vec2 outliner_drag_start_{0.0f, 0.0f};
    bool outliner_drag_live_ = false;
    bool outliner_drag_over_row_ = false;
    i32 selected_vgeo_slice_ = -1;     // Active sub-mesh / material slice selected on the selected VGEO entity
    bool show_vgeo_col_proxies_ = false; // Editor-only preview overlay of invisible VGEO collision slices (e.g. M_Collision)
    int pending_vgeo_detach_ent_ = -1;
    i32 pending_vgeo_detach_slice_ = -1; // >=0: detach one slice; -2: split all active layers into independent bodies
    bool pending_vgeo_detach_dynamic_ = false;

    // Sets (parent >= 0) or clears (parent < 0) the parent of one entity. Refuses cycles. World pose is kept
    // (hier_valid = false makes update_entity_hierarchy re-derive the local offset). Returns true when changed.
    bool set_entity_parent(int child, int parent) {
        if (child < 0 || child >= static_cast<int>(entities.size())) return false;
        if (parent >= static_cast<int>(entities.size()) || parent == child) return false;
        CraftEntity& c = entities[static_cast<usize>(child)];
        u64 pg = 0u;
        if (parent >= 0) {
            pg = ensure_entity_guid(entities[static_cast<usize>(parent)]);
            const u64 cg = ensure_entity_guid(c);
            for (u64 g = pg; g != 0u;) {
                if (g == cg) { toast("Can't parent an object under its own child"); return false; }
                const int gi = find_entity_by_guid(g);
                g = gi >= 0 ? entities[static_cast<usize>(gi)].parent_guid : 0u;
            }
        }
        if (c.parent_guid == pg) return false;
        push_undo(parent >= 0 ? "Set Parent" : "Clear Parent");
        c.parent_guid = pg;
        c.hier_valid = false;
        scene_dirty = true;
        return true;
    }

    WindowAction update_and_draw(renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                 const platform::Input& input, const renderer::Camera& cam,
                                 u32 sw, u32 sh, f32 dt, f64 gpu_ms, bool shadow_cached,
                                 bool headless_capture, bool is_fullscreen, bool is_maximized) {
        WindowAction win_action = WindowAction::None;
        (void)shadow_cached; (void)is_fullscreen; (void)is_maximized;
        ui_time_sec_ += dt;
        if (toast_timer > 0.0f) toast_timer = std::max(0.0f, toast_timer - dt);
        ensure_vfs_initialized();
        sync_entity_identity();
        thumb_cache_.pump_uploads(ui.device(), 2u);
        // Advance non-blocking background GLB import & time-sliced GPU upload (<= 14 ms/frame)
        tick_async_import(world);
        if (rose_active_ || rose_prop_live_) {
            const bool cam_drag = input.is_down(platform::MouseButton::Right) || input.is_down(platform::MouseButton::Middle);
            step_rose_de_mai_showcase(world, dt, input, cam_drag);
        }
        step_disintegrators(world, dt);
        if (loading_scene_ && !import_job_ && import_queue_.empty()) {
            loading_scene_ = false;
            if (conversion_pending_save_) {
                if (save_scene_json(current_scene_path)) scene_dirty = false;
                else scene_dirty = true;
            }
        }
        ui.begin(sw, sh);

        // UI scale = OS display scale (or, at 100 %, a sub-linear resolution boost above 1080p) x the user's
        // Window > UI Scale preference; shrinks only when the window cannot fit a 1280x720 layout.
        // 1080p/720p @100 % = 0.875, 1440p = 1.125, 4K = 1.5 (see nova/editor/ui_layout.hpp + editor_tests).
        if (!layout_restored_) restore_studio_layout(); // saved UI scale must apply from the first frame
        const f32 sc = nova::editor::compute_ui_scale(nova::editor::UiScaleInput{
            static_cast<f32>(sw), static_cast<f32>(sh), os_ui_scale_, ui_scale_pref_});
        desired_cursor = platform::CursorShape::Arrow;
        // When Playing in Viewport with mouse captured for gameplay, block ALL mouse hover/clicks on Studio UI!
        const bool pie_game_focus = (!editor_mode && play_mouse_captured);
        const f32 mx = pie_game_focus ? -1e5f : input.mouse_x();
        const f32 my = pie_game_focus ? -1e5f : input.mouse_y();
        const bool lmb_down = pie_game_focus ? false : input.is_down(platform::MouseButton::Left);
        const bool lmb_press = pie_game_focus ? false : input.was_pressed(platform::MouseButton::Left);
        const bool lmb_dbl = pie_game_focus ? false : input.was_double_clicked(platform::MouseButton::Left);
        const bool lmb_rel = pie_game_focus ? false : input.was_released(platform::MouseButton::Left);

        // A dropdown/popup was open at the end of the last frame and is drawn ON TOP of the toolbar
        // later in this function (11_ui_menus_statusbar.inl). Toolbar clicks are handled earlier
        // (07_ui_toolbar_outliner.inl), before panel_input_blocked is even computed, so they used
        // to fire as well when the user clicked a menu item that overlapped them. Gate those early
        // clicks here; the popups themselves keep using the raw edge.
        const bool popup_modal = (open_top_menu_ >= 0) || (open_vp_menu_ >= 0) || (open_snap_menu_ >= 0) || (dual_shading_menu_pane_ >= 0) ||
                                 show_play_menu_ || show_ctx_menu_ || show_tab_plus_menu_ || show_tools_overflow_menu_ ||
                                 show_shortcuts_modal_ || show_about_modal_ || show_file_menu_ ||
                                 show_exit_dialog_ || show_add_menu_ || cb_ctx_menu_open_ ||
                                 (active_dock_splitter != 0) || pointer_over_floating_window(mx, my, sc);
        const bool ui_lmb_press = lmb_press && !popup_modal;

        if (loading_scene_) {
            const f32 pw = std::min(static_cast<f32>(sw) - 48.0f * sc, 520.0f * sc);
            const f32 px = (static_cast<f32>(sw) - pw) * 0.5f;
            const f32 py = static_cast<f32>(sh) * 0.46f;
            ui.rect(0, 0, static_cast<f32>(sw), static_cast<f32>(sh), {0.025f, 0.035f, 0.052f, 1.0f});
            ui.rect_rounded(px, py - 54.0f * sc, pw, 108.0f * sc, 12.0f * sc,
                            {0.075f, 0.095f, 0.13f, 1.0f}, {0.34f, 0.48f, 0.65f, 0.44f}, 1.2f * sc);
            ui.text(px + 28.0f * sc, py - 22.0f * sc, "Opening project scene", 19.0f * sc, {0.92f, 0.95f, 0.98f, 1.0f});
            const std::string detail = std::format("Loading assets  |  {} remaining", active_task_count());
            ui.text(px + 28.0f * sc, py + 12.0f * sc, detail, 14.0f * sc, {0.64f, 0.72f, 0.82f, 1.0f});
            const f32 bar_w = pw - 56.0f * sc;
            ui.rect_rounded(px + 28.0f * sc, py + 39.0f * sc, bar_w, 5.0f * sc, 2.5f * sc,
                            {0.15f, 0.20f, 0.28f, 1.0f});
            const f32 fraction = active_task_count() == 0 ? 1.0f : 1.0f / static_cast<f32>(active_task_count() + 1);
            ui.rect_rounded(px + 28.0f * sc, py + 39.0f * sc, bar_w * fraction, 5.0f * sc, 2.5f * sc,
                            {0.20f, 0.78f, 0.92f, 0.95f});
            if (show_exit_dialog_) return draw_exit_confirmation(ui, world, static_cast<f32>(sw), static_cast<f32>(sh), sc, mx, my, lmb_press);
            return WindowAction::None;
        }
        if (project_hub) {
            return draw_project_hub(ui, world, input, static_cast<f32>(sw), static_cast<f32>(sh),
                                    sc, mx, my, lmb_press, is_maximized);
        }

        if (editor_mode) {
            debug_paused_ = false;
            debug_step_one_frame_ = false;
        }
        if (!editor_mode && debug_paused_) {
            play_mouse_captured = false;
            if (debug_step_one_frame_) {
                debug_step_one_frame_ = false;
                step_wind_environment(1.0f / 60.0f);
                step_live_simulations(world, cam.position, math::normalize(cam.target - cam.position), cam.up, 1.0f / 60.0f, &input);
            }
        } else {
            step_wind_environment(dt);
            step_live_simulations(world, cam.position, math::normalize(cam.target - cam.position), cam.up, dt, &input);
        }
        step_cutscene_sequencer(dt, cam);
        tick_autosave(dt); // rotating crash-safety autosave while there is unsaved work
        if (!pending_entx_.empty()) {
            // .nscene records for models that finished importing asynchronously after the scene opened
            for (usize ei = 0; ei < entities.size(); ++ei) apply_entx_record(static_cast<int>(ei), world);
            if (!import_job_ && import_queue_.empty()) { pending_entx_.clear(); entx_blob_.clear(); }
        }

        if (!lmb_down) {
            // Keep an armed button id through its release frame: buttons fire on release (UiCtx::click_on_release).
            // Keep ANY armed id (buttons AND numeric fields) through the release frame: a clean click on a number
            // field turns into typing mode on release, which needs its id still set when the Inspector draws.
            if (!lmb_rel) active_slider_id_ = 0;
            active_gizmo_axis_ = -1;
            if (physics_scale_dirty_pending_ && !modal_transform_active_) {
                physics_scale_dirty_pending_ = false;
                physics_world_dirty_ = true;
            }
        }

        auto cycle_rt_view = [&]() {
            // Cycle: 0 (Final Lit) -> 3 (Pure Ray-Traced GI) -> 4 (World Radiance Cache) -> 1 (RT Shadows) -> 2 (RT AO) -> 0
            const u32 cur = render_controls.rt_debug_view;
            render_controls.rt_debug_view = (cur == 0u) ? 3u : (cur == 3u) ? 4u : (cur == 4u) ? 1u : (cur == 1u) ? 2u : 0u;
            render_controls.ray_tracing = true;
            toast(render_controls.rt_debug_view == 3u ? "RT View: PURE GLOBAL ILLUMINATION (Indirect Bounce Light)"
                : render_controls.rt_debug_view == 4u ? "RT View: World Radiance Cache"
                : render_controls.rt_debug_view == 1u ? "RT View: RAY-TRACED SUN SHADOWS"
                : render_controls.rt_debug_view == 2u ? "RT View: RAY-TRACED AO + CREVICE AO"
                                                      : "RT View: FINAL COMBINED RENDER");
        };
        const char* rt_view_short = render_controls.rt_debug_view == 3u ? "GI"
                                  : render_controls.rt_debug_view == 4u ? "WRC"
                                  : render_controls.rt_debug_view == 1u ? "SHDW"
                                  : render_controls.rt_debug_view == 2u ? "AO"
                                                                        : "LIT";

        // Global F6 / F7 / F8 / F9 hotkeys: toggle RT (F6), cycle GI/Shadow/AO inspector (F7), toggle Player Collision (F8), toggle 256+ MegaLights Showcase (F9)!
        if (input.was_pressed(platform::Key::F6)) {
            render_controls.ray_tracing = !render_controls.ray_tracing;
            toast(render_controls.ray_tracing ? "NOVA Lumina RT: ON (Ray-Traced Shadows, GI & AO)"
                                              : "NOVA Lumina RT: OFF (PRISM Raster Lighting)");
        }
        if (input.was_pressed(platform::Key::F7)) {
            cycle_rt_view();
        }
        if (input.was_pressed(platform::Key::F8)) {
            render_controls.player_collision = !render_controls.player_collision;
            toast(render_controls.player_collision ? "Player Collision System: ACTIVE [ON]"
                                                   : "Player Collision System: OFF (Ghost Walk / Noclip)");
        }
        if (input.was_pressed(platform::Key::F9)) {
            toggle_megalights_showcase(cam.position);
        }
        if (input.was_pressed(platform::Key::F10)) {
            if (input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl)) {
                render_controls.nextgen_pt = !render_controls.nextgen_pt;
                if (render_controls.nextgen_pt) {
                    render_controls.path_tracing = false;
                    render_controls.rt_debug_view = 0u;
                }
                toast(render_controls.nextgen_pt
                          ? (render_controls.pt_denoise
                                 ? "NEXTGEN RENDERER: ON (Real-Time SVGF Path Tracer | Shift+F10: Reference | Ctrl+F10: Exit)"
                                 : "NEXTGEN RENDERER: ON (Unbiased Reference PT | Shift+F10: Real-Time | Ctrl+F10: Exit)")
                          : "NEXTGEN RENDERER: OFF (Returned to NOVA WorldRenderer)");
            } else if (input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift)) {
                if (render_controls.nextgen_pt) {
                    render_controls.pt_denoise = !render_controls.pt_denoise;
                    toast(render_controls.pt_denoise
                              ? "NEXTGEN RENDERER: REAL-TIME SVGF MODE"
                              : "NEXTGEN RENDERER: UNBIASED REFERENCE MODE (keep camera still to converge)");
                } else {
                    render_controls.path_tracing = true;
                    render_controls.ray_tracing = true;
                    render_controls.rt_debug_view = 0u;
                    render_controls.pt_denoise = !render_controls.pt_denoise;
                    toast(render_controls.pt_denoise
                              ? "PATH TRACER: REAL-TIME MODE (Dual-Stream + Radiance Cache -> Ground Truth!)"
                              : "PATH TRACER: RAW REFERENCE MODE (Unfiltered 64-tap SSAA RGBA32F Ground Truth)");
                }
            } else {
                render_controls.nextgen_pt = false;
                render_controls.path_tracing = !render_controls.path_tracing;
                if (render_controls.path_tracing) {
                    render_controls.ray_tracing = true;
                    render_controls.rt_debug_view = 0u;
                }
                if (render_controls.path_tracing && !world.path_tracing_ready()) {
                    toast("NOVA PATH TRACER: compiling PSOs in background - Hybrid RT stays live until ready (one-time)");
                } else {
                    toast(render_controls.path_tracing
                              ? (render_controls.pt_denoise
                                     ? "NOVA REAL-TIME PATH TRACER: ON (Dual-Stream -> Ground Truth | Shift+F10: Raw)"
                                     : "NOVA RAW PATH TRACER: ON (Unfiltered 6-Bounce RGBA32F | Shift+F10: Real-Time)")
                              : "NOVA PATH TRACER: OFF (Returned to Real-Time Hybrid RT)");
                }
            }
        }
        if (input.was_pressed(platform::Key::F4)) {
            stream_rec_toggle_req = true;
        }
        if (input.was_pressed(platform::Key::F12)) {
            raw_screenshot_req = true;
            raw_screenshot_deep16 = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
        }
        if (shutter_flash_timer > 0.0f) {
            shutter_flash_timer = std::max(0.0f, shutter_flash_timer - dt);
            const f32 a = (shutter_flash_timer / 0.28f);
            ui.rect(0.0f, 0.0f, static_cast<f32>(sw), static_cast<f32>(sh), {1.0f, 1.0f, 1.0f, a * a * 0.48f});
        }
        if (stream_rec_active && !headless_capture) {
            const int secs = static_cast<int>(stream_rec_elapsed);
            const int mm = secs / 60;
            const int ss = secs % 60;
            const std::string rec_hud = std::format(
                "REC {:02d}:{:02d}  |  {}x{} 60fps  |  {:.1f} MB  |  {:.0f}x COMP  |  VFR {}%  [F4 STOP]",
                mm, ss, stream_rec_w, stream_rec_h, stream_rec_mb, stream_rec_ratio, stream_rec_coalesced_pct);
            const f32 rfs = 12.0f * sc;
            const f32 rbw = ui.measure_text(rec_hud, rfs) + 34.0f * sc;
            const f32 rbh = 28.0f * sc;
            const f32 rbx = 16.0f * sc;
            const f32 rby = static_cast<f32>(sh) - rbh - 16.0f * sc;
            const f32 blink = 0.55f + 0.45f * std::sin(static_cast<f32>(stream_rec_elapsed) * 6.0f);
            ui.rect_rounded(rbx, rby, rbw, rbh, 14.0f * sc, {0.10f, 0.03f, 0.04f, 0.90f},
                            {0.98f, 0.22f, 0.26f, 0.65f + 0.30f * blink}, 1.4f * sc);
            ui.rect_rounded(rbx + 10.0f * sc, rby + 9.0f * sc, 10.0f * sc, 10.0f * sc, 5.0f * sc,
                            {1.0f, 0.20f, 0.24f, blink});
            ui.text(rbx + 26.0f * sc, rby + 7.5f * sc, rec_hud, rfs, {1.0f, 0.92f, 0.93f, 0.98f});
        }

        // During Fullscreen PLAY mode (or headless capture): render only the translucent corner pill!
        // When play_fullscreen == false (default Play-In-Viewport / PIE), keep the full NOVA Studio UI & render game inside Viewport!
        if (!editor_mode && (play_fullscreen || headless_capture)) {
            if (!headless_capture) {
                const f64 ms_p = gpu_ms > 0.0 ? gpu_ms : 2.3;
                const int fps_p = static_cast<int>(std::round(1000.0 / std::max(ms_p, 0.1)));
                const std::string brand = "NOVA Engine";
                const std::string mid = render_controls.path_tracing
                    ? std::format("  |  {} ({} SPP | {} FPS | {:.1f} ms)  |  F10:EXIT",
                                  render_controls.pt_denoise ? "REAL-TIME PT" : "RAW PT",
                                  world.stats().pt_samples, fps_p, ms_p)
                    : std::format("  |  FPS: {}  |  {:.1f} ms  |  F6:RT  |  F7:{}  |  F10:PT",
                                  fps_p, ms_p, rt_view_short);
                const std::string rtx_tag = render_controls.ray_tracing ? "RTX: ON" : "RTX: OFF";
                const f32 fs = 14.0f * sc;
                const f32 w_brand = ui.measure_text(brand, fs);
                const f32 w_mid   = ui.measure_text(mid, fs);
                const f32 w_rtx   = ui.measure_text(rtx_tag, fs);
                const f32 rtx_pad = 14.0f * sc;
                const f32 rtx_box_w = w_rtx + rtx_pad * 2.0f;
                const f32 pw = w_brand + w_mid + rtx_box_w + 42.0f * sc;
                const f32 ph = 36.0f * sc;
                const f32 px = (static_cast<f32>(sw) - pw) * 0.5f, py = 14.0f * sc;
                const Vec4 border_c = render_controls.ray_tracing ? Vec4{0.26f, 0.72f, 0.96f, 0.55f}
                                                                  : Vec4{0.55f, 0.62f, 0.72f, 0.45f};
                ui.rect_rounded(px, py, pw, ph, 18.0f * sc, {0.05f, 0.07f, 0.11f, 0.84f}, border_c, 1.3f * sc);
                const f32 tx = px + 16.0f * sc;
                const f32 ty = py + 9.5f * sc;
                ui.text(tx, ty, brand, fs, {1.00f, 0.76f, 0.34f, 0.98f});
                ui.text(tx + w_brand, ty, mid, fs, {0.88f, 0.93f, 0.98f, 0.94f});
                const f32 rx = px + pw - rtx_box_w - 6.0f * sc;
                const f32 ry = py + 5.0f * sc;
                const f32 rh = ph - 10.0f * sc;
                const Vec4 rtx_bg = render_controls.ray_tracing ? Vec4{0.08f, 0.42f, 0.24f, 0.92f}
                                                                : renderer::ui_alpha(renderer::kNovaStudioTheme.card_hover, 0.85f);
                const Vec4 rtx_fg = render_controls.ray_tracing ? Vec4{0.46f, 1.00f, 0.70f, 1.00f}
                                                                : Vec4{0.78f, 0.82f, 0.88f, 0.92f};
                ui.rect_rounded(rx, ry, rtx_box_w, rh, 13.0f * sc, rtx_bg, rtx_fg, 1.0f * sc);
                ui.text(rx + rtx_pad, ty, rtx_tag, fs, rtx_fg);
                draw_import_progress_bar(ui, sw, sh, sc);
            }
            if (show_exit_dialog_) return draw_exit_confirmation(ui, world, static_cast<f32>(sw), static_cast<f32>(sh), sc, mx, my, lmb_press);
            return win_action;
        }

        const bool shift_f1 = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
        if (editor_mode && !shift_f1 && input.was_pressed(platform::Key::F1)) {
            ui_visible = !ui_visible;
        }
        if (!ui_visible) {
            const std::string hint = "F1 : Show NOVA Craft UI   |   Alt+F : Viewport fullscreen   |   F11 : Window fullscreen";
            ui.rect_rounded(16 * sc, 16 * sc, 330 * sc, 34 * sc, 8 * sc, {0.06f, 0.08f, 0.12f, 0.75f});
            ui.text(28 * sc, 24 * sc, hint, 15 * sc, {0.85f, 0.90f, 0.96f, 0.9f});
            draw_import_progress_bar(ui, sw, sh, sc);
            if (show_exit_dialog_) return draw_exit_confirmation(ui, world, static_cast<f32>(sw), static_cast<f32>(sh), sc, mx, my, lmb_press);
            return win_action;
        }

        if (surface_contact_.timer > 0.0f) {
            surface_contact_.timer = std::max(0.0f, surface_contact_.timer - dt);
        }
        ctx_opened_this_frame_ = false;
        // Smart Right-Click Detector (distinguishes crisp RMB Click -> Context Menu vs RMB Drag -> Camera Fly/Pan!)
        if (editor_mode) {
            if (input.was_pressed(platform::MouseButton::Right)) {
                rmb_press_pos_ = {mx, my};
                rmb_click_candidate_ = true;
            }
            if (input.is_down(platform::MouseButton::Right) && rmb_click_candidate_) {
                if (std::hypot(mx - rmb_press_pos_.x, my - rmb_press_pos_.y) > 4.5f ||
                    input.is_down(platform::Key::W) || input.is_down(platform::Key::A) ||
                    input.is_down(platform::Key::S) || input.is_down(platform::Key::D) ||
                    input.is_down(platform::Key::Q) || input.is_down(platform::Key::E)) {
                    rmb_click_candidate_ = false;
                }
            }
        } else {
            rmb_click_candidate_ = false;
            show_ctx_menu_ = false;
        }
        const bool rmb_short_click = editor_mode && rmb_click_candidate_ && input.was_released(platform::MouseButton::Right);
        if (input.was_released(platform::MouseButton::Right)) {
            rmb_click_candidate_ = false;
        }

        // Hotkeys (only in Editor mode when RMB fly camera is NOT held)
        const bool rmb = input.is_down(platform::MouseButton::Right);
        const bool ctrl = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
        const bool shift = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
        const bool alt = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);
        if (editor_mode && !rmb && focused_text_id == 0) {
            anim_handle_hotkeys(input, ctrl, shift, alt, workspace_mode_ == 2);
            // Shift+A: Blender-style Add menu at the cursor (Cube / Cylinder / Plane / lights / cameras ...)
            if (shift && !ctrl && !alt && input.was_pressed(platform::Key::R) && !mesh_edit.active && !pointer_over_ui_) {
                if (win_retopo_.open) win_retopo_.open = false; else open_retopo_window(); // Smart Retopo menu, no Edit Mode needed
            }
            if (shift && !ctrl && !alt && input.was_pressed(platform::Key::A) && !mesh_edit.active && !pointer_over_ui_) {
                show_add_menu_ = true;
                add_menu_opened_this_frame_ = true;
                add_menu_pos_ = {mx, my};
            }
            if (ctrl && input.was_pressed(platform::Key::Space)) {
                content_browser_open = !content_browser_open;
            }
            if (ctrl && !shift && !alt && input.was_pressed(platform::Key::F)) {
                right_panel_open = true;
                viewport_maximized = false;
                focused_text_id = 9301u; // Inspector search bar
            }
            // Chrome-Style Smooth Tab Cycling (Ctrl+Tab / Ctrl+Shift+Tab) & Quick Split Toggle (Ctrl+1..5)!
            if (ctrl && input.was_pressed(platform::Key::Tab)) {
                cycle_chrome_tab(shift ? -1 : 1);
            }
            if (ctrl && input.was_pressed(platform::Key::Num1)) {
                active_dock_tab_ = -1;
                toast("Tab -> 3D Viewport");
            }
            if (ctrl && (input.was_pressed(platform::Key::Num2) || input.was_pressed(platform::Key::Num3) ||
                         input.was_pressed(platform::Key::Num4) || input.was_pressed(platform::Key::Num5))) {
                const int target_slot = input.was_pressed(platform::Key::Num2) ? 0
                                      : input.was_pressed(platform::Key::Num3) ? 1
                                      : input.was_pressed(platform::Key::Num4) ? 2 : 3;
                int seen = 0;
                for (int tid : chrome_tab_order_) {
                    if (const auto* tw = floating_window_by_id(tid); tw && tw->open && tw->docked) {
                        if (seen == target_slot) {
                            active_dock_tab_ = tid;
                            toast("Tab -> " + chrome_tab_label(tid));
                            break;
                        }
                        ++seen;
                    }
                }
            }
            if (mesh_edit.active) {
                const bool in_modal_transform = (mesh_edit.op_mode == MeshOpMode::ExtrudeDrag ||
                                                 mesh_edit.op_mode == MeshOpMode::ScaleDrag ||
                                                 mesh_edit.op_mode == MeshOpMode::GrabDrag ||
                                                 mesh_edit.op_mode == MeshOpMode::RotateDrag ||
                                                 mesh_edit.op_mode == MeshOpMode::InsetDrag ||
                                                 mesh_edit.op_mode == MeshOpMode::BevelDrag);
                if (mesh_edit.op_mode == MeshOpMode::ExtrudeMenu) {
                    if (input.was_pressed(platform::Key::Num1)) { mesh_edit.op_mode = MeshOpMode::None; mesh_edit.req_modal_extrude = true; }
                    if (input.was_pressed(platform::Key::Num2)) { mesh_edit.op_mode = MeshOpMode::None; mesh_edit.req_modal_extrude_normals = true; }
                    if (input.was_pressed(platform::Key::Num3)) { mesh_edit.op_mode = MeshOpMode::None; mesh_edit.req_modal_extrude_individual = true; }
                } else if (in_modal_transform) {
                    // Blender-style X/Y/Z axis lock during live Scale [S], Grab [G], Rotate [R]
                    if (mesh_edit.op_mode == MeshOpMode::ScaleDrag ||
                        mesh_edit.op_mode == MeshOpMode::GrabDrag ||
                        mesh_edit.op_mode == MeshOpMode::RotateDrag) {
                        if (input.was_pressed(platform::Key::X)) mesh_edit.modal_axis_lock = (mesh_edit.modal_axis_lock == 0) ? -1 : 0;
                        if (input.was_pressed(platform::Key::Y)) mesh_edit.modal_axis_lock = (mesh_edit.modal_axis_lock == 2) ? -1 : 2; // Z-up UI
                        if (input.was_pressed(platform::Key::Z)) mesh_edit.modal_axis_lock = (mesh_edit.modal_axis_lock == 1) ? -1 : 1;
                    }
                    if (input.was_pressed(platform::Key::Enter)) {
                        mesh_edit.op_mode = MeshOpMode::None;
                        toast("Confirmed");
                    }
                } else {
                    if (input.was_pressed(platform::Key::Num1)) { mesh_edit.select_mode = MeshSelectMode::Vertex; mesh_edit.op_mode = MeshOpMode::None; }
                    if (input.was_pressed(platform::Key::Num2)) { mesh_edit.select_mode = MeshSelectMode::Edge;   mesh_edit.op_mode = MeshOpMode::None; }
                    if (input.was_pressed(platform::Key::Num3)) { mesh_edit.select_mode = MeshSelectMode::Face;   mesh_edit.op_mode = MeshOpMode::None; }
                    if (input.was_pressed(platform::Key::W)) gizmo_mode = GizmoMode::Move;
                    if (!ctrl && !alt && input.was_pressed(platform::Key::G)) mesh_edit.req_modal_grab = true;
                    if (!ctrl && !alt && input.was_pressed(platform::Key::R)) mesh_edit.req_modal_rotate = true;
                    if (!ctrl && !alt && input.was_pressed(platform::Key::S)) mesh_edit.req_modal_scale = true;
                    if (alt && !ctrl && input.was_pressed(platform::Key::E)) {
                        mesh_edit.extrude_menu_pos = {mx, my};
                        mesh_edit.op_mode = MeshOpMode::ExtrudeMenu;
                    } else if (!ctrl && !alt && input.was_pressed(platform::Key::E)) {
                        mesh_edit.req_modal_extrude = true;
                    }
                    if (!ctrl && !alt && input.was_pressed(platform::Key::I)) mesh_edit.req_modal_inset = true;
                    if (ctrl && input.was_pressed(platform::Key::B)) mesh_edit.req_modal_bevel = true;
                    if (shift && !ctrl && input.was_pressed(platform::Key::D)) mesh_edit.req_modal_duplicate = true;
                    if (shift && !ctrl && input.was_pressed(platform::Key::R)) apply_mesh_retopo(world);
                    if (ctrl && input.was_pressed(platform::Key::R)) {
                        mesh_edit.op_mode = (mesh_edit.op_mode == MeshOpMode::LoopCut) ? MeshOpMode::None : MeshOpMode::LoopCut;
                        toast(mesh_edit.op_mode == MeshOpMode::LoopCut
                                  ? "Loop Cut ACTIVE: Hover edge, Scroll for cuts, LMB to slice, ESC to cancel"
                                  : "Loop Cut cancelled");
                    }
                    if (!ctrl && (input.was_pressed(platform::Key::X) || input.was_pressed(platform::Key::Delete))) apply_mesh_delete(world);
                    if (!ctrl && !alt && input.was_pressed(platform::Key::F)) apply_mesh_fill(world);
                    if (!ctrl && input.was_pressed(platform::Key::Q)) {
                        mesh_edit.isolate_view = !mesh_edit.isolate_view;
                        toast(mesh_edit.isolate_view ? "Isolate View ON [Q]" : "Isolate View OFF");
                    }
                    if (!ctrl && input.was_pressed(platform::Key::A) &&
                        selected >= 0 && selected < static_cast<int>(entities.size()) &&
                        entities[static_cast<usize>(selected)].poly_mesh.has_value()) {
                        const auto& pm = *entities[static_cast<usize>(selected)].poly_mesh;
                        mesh_edit.clear_selection();
                        if (mesh_edit.select_mode == MeshSelectMode::Vertex) {
                            for (u32 i = 0; i < static_cast<u32>(pm.vertices.size()); ++i) mesh_edit.sel_verts.push_back(i);
                        } else if (mesh_edit.select_mode == MeshSelectMode::Edge) {
                            mesh_edit.sel_edges = pm.unique_edges();
                        } else {
                            for (u32 i = 0; i < static_cast<u32>(pm.faces.size()); ++i) mesh_edit.sel_faces.push_back(i);
                        }
                    }
                    if (ctrl && !shift && input.was_pressed_or_repeat(platform::Key::Z)) {
                        if (!mesh_undo(world)) {
                            toast("Poly Undo: at start (press Tab for Scene Undo)");
                        }
                    }
                    if (ctrl && ((shift && input.was_pressed_or_repeat(platform::Key::Z)) ||
                                 input.was_pressed_or_repeat(platform::Key::Y))) {
                        if (!mesh_redo(world)) {
                            toast("Poly Redo: at latest mesh state");
                        }
                    }
                }
            } else {
                const bool w_pr = (!ctrl && !alt && input.was_pressed(platform::Key::W));
                const bool e_pr = (!ctrl && !alt && input.was_pressed(platform::Key::E));
                const bool r_pr = (!ctrl && !alt && !shift && input.was_pressed(platform::Key::R));
                if (w_pr) { gizmo_mode = GizmoMode::Move;   if (modal_transform_active_) modal_transform_reset_needed_ = true; }
                if (e_pr) { gizmo_mode = GizmoMode::Rotate; if (modal_transform_active_) modal_transform_reset_needed_ = true; }
                if (r_pr) { gizmo_mode = GizmoMode::Scale;  if (modal_transform_active_) modal_transform_reset_needed_ = true; }
                // Dynamic Transform + Axis Lock:
                // R+X / R+Y / R+Z (or W/E + X/Y/Z, chord OR sequence, Shift+X/Y/Z for plane!) launches live dynamic transform!
                if (!ctrl && !alt && selected >= 0 && selected < static_cast<int>(entities.size()) &&
                    (!pointer_over_ui_ || modal_transform_active_)) {
                    int hit_bit = -1;
                    if (input.was_pressed(platform::Key::X))      hit_bit = 0; // X
                    else if (input.was_pressed(platform::Key::Y)) hit_bit = 2; // Z-up UI: Y = internal z (depth)
                    else if (input.was_pressed(platform::Key::Z)) hit_bit = 1; // Z-up UI: Z = internal y (vertical)
                    else if (w_pr || e_pr || r_pr) {
                        // Also catch Z+R / Y+R / X+R chord order (axis key held before pressing R/W/E)
                        if (input.is_down(platform::Key::X))      hit_bit = 0;
                        else if (input.is_down(platform::Key::Y)) hit_bit = 2;
                        else if (input.is_down(platform::Key::Z)) hit_bit = 1;
                    }
                    if (hit_bit >= 0) {
                        const u8 want = shift ? static_cast<u8>(7u ^ (1u << hit_bit)) : static_cast<u8>(1u << hit_bit);
                        const bool can_modal_obj = !pose_ui_.active && !terrain_sculpt_.active &&
                                                   !inspect_sky && !inspect_camera &&
                                                   entities[static_cast<usize>(selected)].visible &&
                                                   !entities[static_cast<usize>(selected)].locked &&
                                                   (clay_scene || !entities[static_cast<usize>(selected)].is_static_village) &&
                                                   entities[static_cast<usize>(selected)].kind != EntityKind::Terrain;
                        if (active_gizmo_axis_ >= 0) {
                            axis_lock_mask_ = (axis_lock_mask_ == want) ? static_cast<u8>(0) : want;
                            toast(axis_lock_mask_ ? std::string("Axis lock: ") + axis_lock_label() : std::string("Axis lock: Free"));
                        } else if (modal_transform_active_) {
                            modal_transform_axis_mask_ = (modal_transform_axis_mask_ == want) ? static_cast<u8>(0) : want;
                            modal_transform_reset_needed_ = true;
                        } else if (can_modal_obj) {
                            modal_transform_req_start_ = true;
                            modal_transform_req_mask_ = want;
                        } else {
                            axis_lock_mask_ = (axis_lock_mask_ == want) ? static_cast<u8>(0) : want;
                            toast(axis_lock_mask_ ? std::string("Axis lock: ") + axis_lock_label() : std::string("Axis lock: Free"));
                        }
                    }
                }
                if (!ctrl && !alt && !pose_ui_.active && input.was_pressed(platform::Key::F) && selected >= 0 && selected < static_cast<int>(entities.size())) {
                    focus_entity(selected, &cam.position);
                }
                if (!ctrl && input.was_pressed(platform::Key::End) && selected >= 0 && selected < static_cast<int>(entities.size())) {
                    snap_selected_to_surface_below(world);
                }
                if (!ctrl && input.was_pressed(platform::Key::H)) {
                    if (alt) show_all_entities(world);
                    else if (shift) solo_selected(world);
                    else if (multi_selected_.size() > 1) {
                        for (int idx : multi_selected_) toggle_entity_visible(idx, world);
                    } else toggle_entity_visible(selected, world);
                }
                if (ctrl && input.was_pressed(platform::Key::H)) {
                    flush_undo();
                    chrono_hud_pinned_ = !chrono_hud_pinned_;
                    if (chrono_hud_pinned_) chrono_hud_timer_ = 4.0f;
                    toast(chrono_hud_pinned_ ? "Chrono-Timeline Scrubber PINNED [Ctrl+H]" : "Chrono-Timeline Scrubber Auto-Hide");
                }
                if (input.was_pressed(platform::Key::I) && !ctrl) {
                    solo_selected(world);
                }
                if (input.was_pressed(platform::Key::C) && !ctrl) {
                    toggle_entity_collider(selected);
                }
                if (!ctrl && input.was_pressed(platform::Key::L) && selected >= 0 && selected < static_cast<int>(entities.size())) {
                    auto& e = entities[static_cast<usize>(selected)];
                    e.locked = !e.locked;
                    toast((e.locked ? "Locked: " : "Unlocked: ") + e.name);
                }
                if (ctrl && !shift && !pose_ui_.active && input.was_pressed_or_repeat(platform::Key::Z)) {
                    if (terrain_sculpt_.active && terrain_sculpt_undo(world, false)) {
                    } else if (actor_studio_owns_undo()) actor_studio_undo(false);
                    else if (!sgb_active_ || !sgb_undo(world)) undo(world);
                }
                if (ctrl && !pose_ui_.active && ((shift && input.was_pressed_or_repeat(platform::Key::Z)) ||
                             input.was_pressed_or_repeat(platform::Key::Y))) {
                    if (terrain_sculpt_.active && terrain_sculpt_undo(world, true)) {
                    } else if (actor_studio_owns_undo()) actor_studio_undo(true);
                    else if (!sgb_active_ || !sgb_redo(world)) redo(world);
                }
            }
            if (ctrl && input.was_pressed(platform::Key::O)) {
                win_action = request_project_action(ProjectAction::OpenProject, world);
            }
            if (ctrl && input.was_pressed(platform::Key::S)) {
                if (shift) {
                    (void)save_scene_as();
                } else {
                    (void)save_active_scene();
                }
            }
            if (ctrl && !shift && input.was_pressed(platform::Key::P) && !pose_ui_.active) parent_selection_to_active();
            if (input.is_down(platform::Key::LeftAlt) && input.was_pressed(platform::Key::P) && !pose_ui_.active) {
                clear_parent_of_selection();
            }
            if (ctrl && input.was_pressed(platform::Key::D) && !pose_ui_.active &&
                selected >= 0 && selected < static_cast<int>(entities.size())) {
                duplicate_selected_entities(world);
            }
            // (Del over the Blueprint canvas deletes the graph node, not the selected scene object.)
            if (input.was_pressed(platform::Key::Delete) && selected >= 0 && selected < static_cast<int>(entities.size()) &&
                ui_time_sec_ - bp_canvas_hover_t_ > 0.1f && !pose_ui_.active) { // Pose Editor: Del resets a joint
                if (multi_selected_.size() > 1) {
                    std::vector<int> sorted_ids(multi_selected_.begin(), multi_selected_.end());
                    std::sort(sorted_ids.begin(), sorted_ids.end(), std::greater<int>());
                    for (int idx : sorted_ids) {
                        if (idx >= 0 && idx < static_cast<int>(entities.size())) {
                            delete_entity(idx, world);
                        }
                    }
                    clear_multi_select();
                } else {
                    delete_entity(selected, world);
                    clear_multi_select();
                }
            }
        }

        // Layout metrics (NOVA Studio 1.0 exact 5-zone dock grid + 24px FrostEd Status Bar!)
        const f32 title_h    = 40.0f * sc;
        const f32 bar_h      = 46.0f * sc;
        const f32 top_h      = title_h + bar_h;
        const f32 status_h   = viewport_maximized ? 0.0f : (24.0f * sc);
        const f32 gap        = 6.0f * sc;
        const f32 pad        = gap;
        const f32 W = static_cast<f32>(sw);
        const f32 H = static_cast<f32>(sh);
        const f32 nav_rail_w = 0.0f; // Removed redundant far-left vertical icon rail to maximize 3D Viewport space!

        // ---- LIVE ZERO-LAG DOCK SPLITTERS (Drag seams between Scene Hierarchy, Viewport, Inspector & Content Browser!)
        if (!lmb_down || viewport_maximized || pie_game_focus) {
            active_dock_splitter = 0;
        }
        const bool can_split = !viewport_maximized && !pie_game_focus &&
                               (open_top_menu_ < 0) && (open_vp_menu_ < 0) && (open_snap_menu_ < 0) && (dual_shading_menu_pane_ < 0) && !show_play_menu_ && !show_ctx_menu_ &&
                               !show_shortcuts_modal_ && !show_about_modal_ && !show_exit_dialog_ &&
                               !pointer_over_floating_window(mx, my, sc) && (active_slider_id_ == 0) &&
                               (active_gizmo_axis_ < 0) && !modal_transform_active_ && (ortho_drag_pane_ < 0);
        const f32 max_left_u  = std::max(200.0f, (W - nav_rail_w - (right_panel_open ? dock_right_w * sc : 0.0f) - 260.0f * sc) / std::max(sc, 0.25f));
        const f32 max_right_u = std::max(260.0f, (W - nav_rail_w - (left_panel_open ? dock_left_w * sc : 0.0f) - 260.0f * sc) / std::max(sc, 0.25f));
        const f32 max_bot_u   = std::max(140.0f, (H - top_h - status_h - 210.0f * sc) / std::max(sc, 0.25f));
        dock_left_w   = std::clamp(dock_left_w,   180.0f, std::min(520.0f, max_left_u));
        dock_right_w  = std::clamp(dock_right_w,  260.0f, std::min(640.0f, max_right_u));
        dock_bottom_h = std::clamp(dock_bottom_h, 120.0f, std::min(520.0f, max_bot_u));

        const f32 split_hit = 5.0f * sc;
        const f32 corner_hit = 10.0f * sc;
        const f32 cur_left_x  = nav_rail_w + gap + dock_left_w * sc + gap * 0.5f;
        const f32 cur_right_x = W - dock_right_w * sc - gap * 1.5f;
        const f32 cur_bot_y   = H - status_h - (content_browser_open ? dock_bottom_h * sc : 36.0f * sc) - gap * 1.5f;

        // 2D Corner intersections (drag diagonally to resize width + height simultaneously!)
        const bool hov_split_bl = can_split && left_panel_open && content_browser_open &&
                                  (std::abs(mx - cur_left_x) <= corner_hit && std::abs(my - cur_bot_y) <= corner_hit);
        const bool hov_split_br = can_split && right_panel_open && content_browser_open &&
                                  (std::abs(mx - cur_right_x) <= corner_hit && std::abs(my - cur_bot_y) <= corner_hit);
        const bool hov_split_l = can_split && left_panel_open && !hov_split_bl &&
                                 (std::abs(mx - cur_left_x) <= split_hit && my >= top_h + gap && my <= cur_bot_y);
        const bool hov_split_r = can_split && right_panel_open && !hov_split_br &&
                                 (std::abs(mx - cur_right_x) <= split_hit && my >= top_h + gap && my <= H - status_h - gap);
        const bool hov_split_b = can_split && content_browser_open && !hov_split_bl && !hov_split_br &&
                                 (std::abs(my - cur_bot_y) <= split_hit && mx >= nav_rail_w + gap &&
                                  mx <= (right_panel_open ? (W - dock_right_w * sc - gap * 2.0f) : (W - gap)));

        if (active_dock_splitter == 0) {
            if (hov_split_bl) {
                desired_cursor = platform::CursorShape::ResizeNESW;
                if (lmb_dbl) { dock_left_w = 276.0f; dock_bottom_h = 248.0f; toast("Hierarchy & Content Browser size reset"); }
                else if (lmb_press) active_dock_splitter = 9;
            } else if (hov_split_br) {
                desired_cursor = platform::CursorShape::ResizeNWSE;
                if (lmb_dbl) { dock_right_w = 368.0f; dock_bottom_h = 248.0f; toast("Inspector & Content Browser size reset"); }
                else if (lmb_press) active_dock_splitter = 10;
            } else if (hov_split_l) {
                desired_cursor = platform::CursorShape::ResizeEW;
                if (lmb_dbl) { dock_left_w = 276.0f; toast("Scene Hierarchy width reset"); }
                else if (lmb_press) active_dock_splitter = 1;
            } else if (hov_split_r) {
                desired_cursor = platform::CursorShape::ResizeEW;
                if (lmb_dbl) { dock_right_w = 368.0f; toast("Inspector width reset"); }
                else if (lmb_press) active_dock_splitter = 2;
            } else if (hov_split_b) {
                desired_cursor = platform::CursorShape::ResizeNS;
                if (lmb_dbl) { dock_bottom_h = 248.0f; toast("Content Browser height reset"); }
                else if (lmb_press) active_dock_splitter = 3;
            }
        }
        if (active_dock_splitter == 1 && lmb_down) {
            desired_cursor = platform::CursorShape::ResizeEW;
            dock_left_w = std::clamp((mx - nav_rail_w - gap * 1.5f) / std::max(sc, 0.25f), 180.0f, std::min(520.0f, max_left_u));
        } else if (active_dock_splitter == 2 && lmb_down) {
            desired_cursor = platform::CursorShape::ResizeEW;
            dock_right_w = std::clamp((W - mx - gap * 1.5f) / std::max(sc, 0.25f), 260.0f, std::min(640.0f, max_right_u));
        } else if (active_dock_splitter == 3 && lmb_down) {
            desired_cursor = platform::CursorShape::ResizeNS;
            dock_bottom_h = std::clamp((H - status_h - my - gap * 1.5f) / std::max(sc, 0.25f), 120.0f, std::min(520.0f, max_bot_u));
        } else if (active_dock_splitter == 9 && lmb_down) {
            desired_cursor = platform::CursorShape::ResizeNESW;
            dock_left_w = std::clamp((mx - nav_rail_w - gap * 1.5f) / std::max(sc, 0.25f), 180.0f, std::min(520.0f, max_left_u));
            dock_bottom_h = std::clamp((H - status_h - my - gap * 1.5f) / std::max(sc, 0.25f), 120.0f, std::min(520.0f, max_bot_u));
        } else if (active_dock_splitter == 10 && lmb_down) {
            desired_cursor = platform::CursorShape::ResizeNWSE;
            dock_right_w = std::clamp((W - mx - gap * 1.5f) / std::max(sc, 0.25f), 260.0f, std::min(640.0f, max_right_u));
            dock_bottom_h = std::clamp((H - status_h - my - gap * 1.5f) / std::max(sc, 0.25f), 120.0f, std::min(520.0f, max_bot_u));
        }

        const f32 left_w     = (left_panel_open && !viewport_maximized) ? (dock_left_w * sc) : 0.0f;
        const f32 right_w    = (right_panel_open && !viewport_maximized) ? (dock_right_w * sc) : 0.0f;
        const f32 cb_h       = viewport_maximized ? 0.0f : (content_browser_open ? (dock_bottom_h * sc) : (36.0f * sc));

        const f32 vp_panel_x = viewport_maximized ? gap : (nav_rail_w + gap + (left_panel_open ? (left_w + gap) : 0.0f));
        const f32 vp_panel_y = top_h + gap;
        const f32 vp_panel_w = std::max(160.0f, W - vp_panel_x - (right_panel_open && !viewport_maximized ? (right_w + gap * 2.0f) : gap));
        const f32 vp_panel_h = std::max(140.0f, H - status_h - vp_panel_y - (viewport_maximized ? gap : (cb_h + gap * 2.0f)));
        const f32 vp_tab_h   = viewport_maximized ? 0.0f : (34.0f * sc);

        // Inner 3D canvas bounds (vwrap) inside the framed Viewport panel!
        const f32 vp_x0 = vp_panel_x + 6.0f * sc;
        const f32 vp_x1 = vp_panel_x + vp_panel_w - 6.0f * sc;
        const f32 vp_y0 = vp_panel_y + vp_tab_h;
        const f32 vp_y1 = vp_panel_y + vp_panel_h - 6.0f * sc;

        // Validate active Chrome Docked Tab & compute Side-by-Side Split OR Full-Tab rect!
        if (active_dock_tab_ >= 0) {
            const auto* dw = floating_window_by_id(active_dock_tab_);
            if (!dw || !dw->open || !dw->docked) active_dock_tab_ = -1;
        }
        const bool has_docked_tab = (active_dock_tab_ >= 0 && !viewport_maximized &&
                                     (editor_mode || (!play_fullscreen && dock_split_mode_)));
        const f32 total_vp_w = std::max(120.0f, vp_x1 - vp_x0);
        const f32 total_vp_h = std::max(64.0f, vp_y1 - vp_y0);
        f32 active_vp_x1 = vp_x1;
        bool hov_split_center = false;
        docked_pane_rect_ = {0.0f, 0.0f, 0.0f, 0.0f};
        if (has_docked_tab && dock_split_mode_ && total_vp_w >= 460.0f * sc) {
            const f32 div_gap = 6.0f * sc;
            f32 split_x = vp_x0 + total_vp_w * dock_split_ratio_;
            hov_split_center = can_split && (std::abs(mx - split_x) <= split_hit && my >= vp_y0 && my <= vp_y1);
            if (active_dock_splitter == 0 && hov_split_center) {
                desired_cursor = platform::CursorShape::ResizeEW;
                if (lmb_dbl) { dock_split_ratio_ = 0.50f; toast("Side-by-Side Split reset to 50 / 50"); }
                else if (lmb_press) active_dock_splitter = 4;
            }
            if (active_dock_splitter == 4 && lmb_down) {
                desired_cursor = platform::CursorShape::ResizeEW;
                dock_split_ratio_ = std::clamp((mx - vp_x0) / std::max(total_vp_w, 1.0f), 0.28f, 0.76f);
            }
            split_x = vp_x0 + total_vp_w * dock_split_ratio_;
            active_vp_x1 = std::max(vp_x0 + 140.0f * sc, split_x - div_gap * 0.5f);
            const f32 pane_x = active_vp_x1 + div_gap;
            docked_pane_rect_ = {pane_x, vp_y0, std::max(160.0f * sc, vp_x1 - pane_x), total_vp_h};
        } else if (has_docked_tab) {
            // Full Chrome Tab mode: docked tool fills the entire central workspace cleanly!
            docked_pane_rect_ = {vp_x0, vp_y0, total_vp_w, total_vp_h};
        }

        const f32 split_top = vp_y0 + 36.0f * sc;
        const f32 split_w = std::max(64.0f, active_vp_x1 - vp_x0);
        const f32 split_h = std::max(64.0f, vp_y1 - split_top);
        const f32 split_gap = 6.0f * sc;
        second_viewport_rect = {0.0f, 0.0f, 0.0f, 0.0f};
        bool hov_split_dual = false;
        bool hov_split_quad_v = false;
        bool hov_split_quad_h = false;
        bool hov_split_quad_c = false;
        f32 quad_lw = (split_w - split_gap) * 0.5f;
        f32 quad_rw = quad_lw;
        f32 quad_th = (split_h - split_gap) * 0.5f;
        f32 quad_bh = quad_th;
        if (viewport_layout == ViewportLayout::DualCam && editor_mode && split_w >= 320.0f * sc) {
            f32 dual_x = vp_x0 + split_w * dual_split_ratio;
            hov_split_dual = can_split && (std::abs(mx - dual_x) <= split_hit && my >= split_top && my <= vp_y1);
            if (active_dock_splitter == 0 && hov_split_dual) {
                desired_cursor = platform::CursorShape::ResizeEW;
                if (lmb_dbl) { dual_split_ratio = 0.58f; toast("Dual Viewport split reset (58 / 42)"); }
                else if (lmb_press) active_dock_splitter = 5;
            }
            if (active_dock_splitter == 5 && lmb_down) {
                desired_cursor = platform::CursorShape::ResizeEW;
                dual_split_ratio = std::clamp((mx - vp_x0) / std::max(split_w, 1.0f), 0.28f, 0.78f);
            }
            dual_x = vp_x0 + split_w * dual_split_ratio;
            const f32 lw = std::max(140.0f * sc, dual_x - vp_x0 - split_gap * 0.5f);
            const f32 rx = vp_x0 + lw + split_gap;
            const f32 rw = std::max(140.0f * sc, (vp_x0 + split_w) - rx);
            main_viewport_rect = {vp_x0, split_top, lw, split_h};
            second_viewport_rect = {rx, split_top, rw, split_h};
        } else if (viewport_layout == ViewportLayout::Split2) {
            f32 qx = vp_x0 + split_w * quad_split_x;
            hov_split_quad_v = can_split && editor_mode && (std::abs(mx - qx) <= split_hit && my >= split_top && my <= vp_y1);
            if (active_dock_splitter == 0 && hov_split_quad_v) {
                desired_cursor = platform::CursorShape::ResizeEW;
                if (lmb_dbl) { quad_split_x = 0.50f; toast("2-Split Viewport reset (50 / 50)"); }
                else if (lmb_press) active_dock_splitter = 6;
            }
            if (active_dock_splitter == 6 && lmb_down) {
                desired_cursor = platform::CursorShape::ResizeEW;
                quad_split_x = std::clamp((mx - vp_x0) / std::max(split_w, 1.0f), 0.20f, 0.80f);
            }
            qx = vp_x0 + split_w * quad_split_x;
            quad_lw = std::clamp(qx - vp_x0 - split_gap * 0.5f, 96.0f * sc, std::max(96.0f * sc, split_w - split_gap - 96.0f * sc));
            quad_rw = std::max(64.0f, split_w - split_gap - quad_lw);
            main_viewport_rect = {vp_x0, split_top, quad_lw, split_h};
        } else if (viewport_layout == ViewportLayout::Quad4) {
            f32 qx = vp_x0 + split_w * quad_split_x;
            f32 qy = split_top + split_h * quad_split_y;
            const bool over_qv = can_split && editor_mode && (std::abs(mx - qx) <= split_hit && my >= split_top && my <= vp_y1);
            const bool over_qh = can_split && editor_mode && (std::abs(my - qy) <= split_hit && mx >= vp_x0 && mx <= active_vp_x1);
            hov_split_quad_c = can_split && editor_mode &&
                               (std::abs(mx - qx) <= corner_hit && std::abs(my - qy) <= corner_hit);
            hov_split_quad_v = over_qv && !hov_split_quad_c;
            hov_split_quad_h = over_qh && !hov_split_quad_c;
            if (active_dock_splitter == 0) {
                if (hov_split_quad_c) {
                    desired_cursor = platform::CursorShape::Move;
                    if (lmb_dbl) { quad_split_x = 0.50f; quad_split_y = 0.50f; toast("4-Quad Viewport reset (50 / 50)"); }
                    else if (lmb_press) active_dock_splitter = 8;
                } else if (hov_split_quad_v) {
                    desired_cursor = platform::CursorShape::ResizeEW;
                    if (lmb_dbl) { quad_split_x = 0.50f; toast("4-Quad horizontal split reset"); }
                    else if (lmb_press) active_dock_splitter = 6;
                } else if (hov_split_quad_h) {
                    desired_cursor = platform::CursorShape::ResizeNS;
                    if (lmb_dbl) { quad_split_y = 0.50f; toast("4-Quad vertical split reset"); }
                    else if (lmb_press) active_dock_splitter = 7;
                }
            }
            if (active_dock_splitter == 6 && lmb_down) {
                desired_cursor = platform::CursorShape::ResizeEW;
                quad_split_x = std::clamp((mx - vp_x0) / std::max(split_w, 1.0f), 0.20f, 0.80f);
            } else if (active_dock_splitter == 7 && lmb_down) {
                desired_cursor = platform::CursorShape::ResizeNS;
                quad_split_y = std::clamp((my - split_top) / std::max(split_h, 1.0f), 0.20f, 0.80f);
            } else if (active_dock_splitter == 8 && lmb_down) {
                desired_cursor = platform::CursorShape::Move;
                quad_split_x = std::clamp((mx - vp_x0) / std::max(split_w, 1.0f), 0.20f, 0.80f);
                quad_split_y = std::clamp((my - split_top) / std::max(split_h, 1.0f), 0.20f, 0.80f);
            }
            qx = vp_x0 + split_w * quad_split_x;
            qy = split_top + split_h * quad_split_y;
            quad_lw = std::clamp(qx - vp_x0 - split_gap * 0.5f, 96.0f * sc, std::max(96.0f * sc, split_w - split_gap - 96.0f * sc));
            quad_rw = std::max(64.0f, split_w - split_gap - quad_lw);
            quad_th = std::clamp(qy - split_top - split_gap * 0.5f, 72.0f * sc, std::max(72.0f * sc, split_h - split_gap - 72.0f * sc));
            quad_bh = std::max(64.0f, split_h - split_gap - quad_th);
            main_viewport_rect = {vp_x0, split_top, quad_lw, quad_th};
        } else if (viewport_maximized) {
            main_viewport_rect = {0.0f, 0.0f, W, H};
        } else {
            main_viewport_rect = {vp_x0, vp_y0, std::max(64.0f, active_vp_x1 - vp_x0), total_vp_h};
        }

        const f32 cb_hit_y = H - status_h - cb_h - gap;
        over_status_bar_ = !viewport_maximized && (my >= H - status_h);
        over_content_browser_ = !viewport_maximized && !over_status_bar_ && (my >= cb_hit_y && mx >= nav_rail_w && mx <= W - right_w - gap);
        const bool over_top   = (my <= top_h + gap);
        const bool over_rail  = false;
        const bool over_left  = left_panel_open && !viewport_maximized && (mx >= nav_rail_w && mx <= nav_rail_w + gap + left_w + gap && my < cb_hit_y);
        const bool over_right = right_panel_open && !viewport_maximized && !over_status_bar_ && (mx >= W - right_w - gap);
        const bool over_vp_tabs = (mx >= vp_panel_x && mx <= vp_panel_x + vp_panel_w && my >= vp_panel_y && my <= vp_y0);
        const bool over_docked_pane = has_docked_tab &&
                                      (mx >= docked_pane_rect_.x && mx <= docked_pane_rect_.x + docked_pane_rect_.z &&
                                       my >= docked_pane_rect_.y && my <= docked_pane_rect_.y + docked_pane_rect_.w);
        const f32 rail_hit_w = mesh_edit.active ? (116.0f * sc) : 0.0f;
        const f32 rail_hit_h = mesh_edit.active ? (458.0f * sc) : 0.0f;
        const bool over_vp_hud = (editor_mode && my >= vp_y0 && my <= vp_y0 + 36.0f * sc && mx >= vp_x0 && mx <= active_vp_x1) ||
                                 (editor_mode && mesh_edit.active && mx >= vp_x0 && mx <= vp_x0 + rail_hit_w && my >= vp_y0 + 44.0f * sc && my <= vp_y0 + 44.0f * sc + rail_hit_h);
        const bool over_ortho_pane = editor_mode && (viewport_layout != ViewportLayout::Single) &&
                                     (mx >= vp_x0 && mx <= active_vp_x1 && my >= split_top && my <= vp_y1) &&
                                     !(mx >= main_viewport_rect.x && mx <= main_viewport_rect.x + main_viewport_rect.z &&
                                       my >= main_viewport_rect.y && my <= main_viewport_rect.y + main_viewport_rect.w);
        const bool over_prog  = (import_job_ != nullptr && my >= vp_y1 - 110.0f * sc && my <= vp_y1 - 8.0f * sc &&
                                 mx >= (vp_x0 + active_vp_x1) * 0.5f - 270.0f * sc && mx <= (vp_x0 + active_vp_x1) * 0.5f + 270.0f * sc);
        pointer_over_ui_ = over_top || over_rail || over_left || over_right || over_content_browser_ || over_status_bar_ ||
                           over_vp_tabs || over_vp_hud || over_ortho_pane || over_prog || over_docked_pane ||
                           (game_ui_studio_.edit_layout_mode && game_ui_studio_.layout_capturing_pointer) ||
                           hov_split_l || hov_split_r || hov_split_b || hov_split_bl || hov_split_br ||
                           hov_split_center || hov_split_dual || hov_split_quad_v || hov_split_quad_h || hov_split_quad_c ||
                           (active_dock_splitter != 0) ||
                           pointer_over_floating_window(mx, my, sc) || show_tab_plus_menu_ || show_tools_overflow_menu_ ||
                           (open_top_menu_ >= 0) || (open_vp_menu_ >= 0) || (open_snap_menu_ >= 0) || (dual_shading_menu_pane_ >= 0) || show_play_menu_ || show_ctx_menu_ || show_shortcuts_modal_ || show_about_modal_ ||
                           show_file_menu_ || show_exit_dialog_ || show_add_menu_ || cb_ctx_menu_open_ ||
                           (active_slider_id_ != 0) || (dragging_prefab_ >= 0) || (cb_drag_.active() && cb_drag_started_);
        // A press that started on UI owns the mouse until release: dragging a slider/bar must never leak into
        // the 3D world (gizmo drag, picking, camera) even if the pointer drifts over the viewport meanwhile.
        if (!lmb_down) ui_press_capture_ = false;
        else if (lmb_press && pointer_over_ui_) ui_press_capture_ = true;
        if (ui_press_capture_) pointer_over_ui_ = true;

        // In Play-In-Viewport (PIE): clicking inside the live Game Viewport captures mouse for FPS look/shoot!
        if (!editor_mode && !play_fullscreen && !play_mouse_captured && lmb_press && !pointer_over_ui_ &&
            mx >= main_viewport_rect.x && mx <= main_viewport_rect.x + main_viewport_rect.z &&
            my >= main_viewport_rect.y && my <= main_viewport_rect.y + main_viewport_rect.w) {
            play_mouse_captured = true;
        }

        // Smooth mouse-wheel scrolling inside the Left Panel!
        if (over_left && !rmb && std::abs(input.wheel_delta()) > 0.01f) {
            const usize ti = static_cast<usize>(left_tab);
            left_scroll_[ti] = std::max(0.0f, left_scroll_[ti] - input.wheel_delta() * 42.0f * sc);
        }

        // Camera projection helpers for 3D Gizmos & Raycasting (exact match for Single, 2-Split & 4-Quad!)
        const f32 m_x = main_viewport_rect.x;
        const f32 m_y = main_viewport_rect.y;
        const f32 m_w = std::max(main_viewport_rect.z, 1.0f);
        const f32 m_h = std::max(main_viewport_rect.w, 1.0f);
        const f32 aspect = m_w / m_h;
        const Mat4 view = math::look_at(cam.position, cam.target, cam.up);
        const Mat4 proj = math::perspective(cam.fov_y, aspect, cam.z_near, cam.z_far);
        const Mat4 vp = proj * view;

        auto project_3d = [&](const Vec3& p, Vec2& out_px) -> bool {
            const Vec4 clip = vp * Vec4{p.x, p.y, p.z, 1.0f};
            if (clip.w <= 0.05f) return false;
            const f32 inv_w = 1.0f / clip.w;
            out_px.x = m_x + (clip.x * inv_w * 0.5f + 0.5f) * m_w;
            out_px.y = m_y + (clip.y * inv_w * 0.5f + 0.5f) * m_h;
            return true;
        };

        auto screen_ray = [&](f32 sx, f32 sy, Vec3& ro, Vec3& rd) {
            const Vec3 fwd = math::normalize(cam.target - cam.position);
            const Vec3 right = math::normalize(math::cross(fwd, cam.up));
            const Vec3 up = math::cross(right, fwd);
            const f32 tan_y = std::tan(cam.fov_y * 0.5f);
            const f32 tan_x = tan_y * aspect;
            const f32 ndc_x = ((sx - m_x) / m_w) * 2.0f - 1.0f;
            const f32 ndc_y = ((sy - m_y) / m_h) * 2.0f - 1.0f;
            ro = cam.position;
            rd = math::normalize(fwd + right * (ndc_x * tan_x) - up * (ndc_y * tan_y));
        };

        // Exact 3D Ray-to-Axis closest point solver (zero feedback loop, 1:1 cursor tracking, never shoots off!)
        auto ray_closest_axis_t = [](const Vec3& ro, const Vec3& rd, const Vec3& origin, const Vec3& axis,
                                     f32& out_t, f32& out_ray_s) -> bool {
            const Vec3 w0 = origin - ro;
            const f32 b = math::dot(axis, rd);
            const f32 denom = 1.0f - b * b;
            if (denom < 0.035f) return false; // ray nearly parallel to axis (< ~11 deg)
            const f32 d = math::dot(axis, w0);
            const f32 e = math::dot(rd, w0);
            const f32 t = (b * e - d) / denom;
            const f32 s = e + b * t;
            if (s <= 0.20f) return false; // behind camera near plane
            out_t = t;
            out_ray_s = s;
            return true;
        };

        auto raycast_ground = [&](f32 sx, f32 sy) -> Vec3 {
            Vec3 ro, rd;
            screen_ray(sx, sy, ro, rd);
            f32 t = 7.5f;
            for (int step = 0; step < 72; ++step) {
                const f32 ft = 0.8f + static_cast<f32>(step) * 0.55f;
                const Vec3 p = ro + rd * ft;
                const f32 gh = ground_height_at(p.x, p.z) + 0.02f;
                if (p.y <= gh) {
                    t = ft;
                    break;
                }
            }
            Vec3 hit = ro + rd * t;
            hit.y = ground_height_at(hit.x, hit.z) + 0.02f;
            if (snap_enabled) {
                const f32 step = std::max(snap_step, 0.05f);
                hit.x = std::round(hit.x / step) * step;
                hit.z = std::round(hit.z / step) * step;
            }
            return hit;
        };

        // Exact 3D Focus Raycaster for IMAX Auto-Focus (AF-C) & Focus Picker Wand!
        // Intersects all visible 3D scene entities (true oriented OBBs) + terrain/ground plane!
        auto raycast_focus_point = [&](f32 sx, f32 sy, f32& out_dist, Vec3& out_world, std::string& out_name) -> bool {
            Vec3 ro, rd;
            screen_ray(sx, sy, ro, rd);
            f32 best_t = 120.0f;
            bool found = false;
            out_name = "Background";
            for (usize i = 0; i < entities.size(); ++i) {
                const auto& e = entities[i];
                if (!e.visible || (!clay_scene && e.is_static_village) || e.kind == EntityKind::Terrain) continue;
                const Mat4 rot = e.rotation_matrix();
                const Vec3 c = e.world_center();
                const Vec3 d_w = ro - c;
                const Vec3 ro_l{
                    d_w.x * rot.m[0][0] + d_w.y * rot.m[0][1] + d_w.z * rot.m[0][2],
                    d_w.x * rot.m[1][0] + d_w.y * rot.m[1][1] + d_w.z * rot.m[1][2],
                    d_w.x * rot.m[2][0] + d_w.y * rot.m[2][1] + d_w.z * rot.m[2][2],
                };
                const Vec3 rd_l{
                    rd.x * rot.m[0][0] + rd.y * rot.m[0][1] + rd.z * rot.m[0][2],
                    rd.x * rot.m[1][0] + rd.y * rot.m[1][1] + rd.z * rot.m[1][2],
                    rd.x * rot.m[2][0] + rd.y * rot.m[2][1] + rd.z * rot.m[2][2],
                };
                const Vec3 he{std::abs(e.half_extents.x * e.scale.x) + 0.015f,
                              std::abs(e.half_extents.y * e.scale.y) + 0.015f,
                              std::abs(e.half_extents.z * e.scale.z) + 0.015f};
                const f32 r_o[3] = {ro_l.x, ro_l.y, ro_l.z};
                const f32 r_d[3] = {rd_l.x, rd_l.y, rd_l.z};
                const f32 h_e[3] = {he.x, he.y, he.z};
                f32 t_near = -1e9f, t_far = 1e9f;
                bool hit = true;
                for (int ax = 0; ax < 3; ++ax) {
                    if (std::abs(r_d[ax]) < 1e-7f) {
                        if (r_o[ax] < -h_e[ax] || r_o[ax] > h_e[ax]) { hit = false; break; }
                    } else {
                        const f32 inv_d = 1.0f / r_d[ax];
                        f32 t0 = (-h_e[ax] - r_o[ax]) * inv_d;
                        f32 t1 = ( h_e[ax] - r_o[ax]) * inv_d;
                        if (t0 > t1) std::swap(t0, t1);
                        t_near = std::max(t_near, t0);
                        t_far  = std::min(t_far,  t1);
                        if (t_near > t_far) { hit = false; break; }
                    }
                }
                if (!hit || t_far < 0.25f) continue;
                const f32 ht = (t_near >= 0.25f) ? t_near : t_far;
                if (ht < best_t) {
                    best_t = ht;
                    out_world = ro + rd * ht;
                    out_name = e.name;
                    found = true;
                }
            }
            if (!found) {
                for (int step = 0; step < 80; ++step) {
                    const f32 ft = 0.5f + static_cast<f32>(step) * 0.75f;
                    const Vec3 p = ro + rd * ft;
                    if (p.y <= ground_height_at(p.x, p.z) + 0.03f) {
                        best_t = ft;
                        out_world = p;
                        out_name = "Ground";
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                out_dist = 45.0f;
                out_world = ro + rd * 45.0f;
                return false;
            }
            // Convert hit point to exact camera view-space Z depth (matches GPU linear_depth!)
            const Vec3 cam_fwd_n = math::normalize(cam.target - cam.position);
            const f32 z_view = math::dot(out_world - cam.position, cam_fwd_n);
            out_dist = std::clamp(z_view, 0.30f, 120.0f);
            return true;
        };

        // Live IMAX Cinema Auto-Focus (AF-C) + 3D Locked Focus Tracking + Smooth Follow-Focus Rack Motor!
        const bool dof_active_now = (editor_mode ? camera_rig.pilot_camera : camera_rig.apply_in_play_mode) &&
                                    (camera_rig.lens.dof_strength > 0.005f || camera_rig.focus_pick_mode);
        if (dof_active_now) {
            if (camera_rig.focus_pick_mode && !pointer_over_ui_) {
                // Live hover preview while aiming the Focus Picker Wand!
                f32 hover_d = camera_rig.target_focus_distance;
                Vec3 hover_p = camera_rig.focus_world_pos;
                std::string hover_nm;
                if (raycast_focus_point(mx, my, hover_d, hover_p, hover_nm)) {
                    camera_rig.target_focus_distance = hover_d;
                    camera_rig.focus_world_pos = hover_p;
                    camera_rig.focus_target_name = hover_nm;
                    camera_rig.focus_point_uv = {std::clamp((mx - m_x) / std::max(m_w, 1.0f), 0.02f, 0.98f),
                                                 std::clamp((my - m_y) / std::max(m_h, 1.0f), 0.02f, 0.98f)};
                }
                if (lmb_press) {
                    camera_rig.focus_point_locked = true;
                    camera_rig.focus_pick_mode = false;
                    camera_rig.pilot_camera = true;
                    if (camera_rig.lens.dof_strength < 0.10f) {
                        camera_rig.lens.dof_strength = 0.78f;
                        camera_rig.lens.aperture_fstop = 1.8f;
                    }
                    toast(std::format("Focus locked: {:.2f} m ({})",
                                      camera_rig.target_focus_distance, camera_rig.focus_target_name));
                    pointer_over_ui_ = true; // consume click so object selection doesn't steal it!
                } else if (input.was_pressed(platform::MouseButton::Right) || input.was_pressed(platform::Key::Escape)) {
                    camera_rig.focus_pick_mode = false;
                    toast("Focus Wand cancelled");
                }
            } else if (camera_rig.focus_point_locked) {
                // 3D Real-Time Tracking AF: keeps sharp focus on the exact 3D point you clicked even as you move!
                const Vec3 cam_fwd_n = math::normalize(cam.target - cam.position);
                const f32 z_view = math::dot(camera_rig.focus_world_pos - cam.position, cam_fwd_n);
                camera_rig.target_focus_distance = std::clamp(z_view, 0.30f, 120.0f);
                Vec2 proj_px;
                if (project_3d(camera_rig.focus_world_pos, proj_px)) {
                    camera_rig.focus_point_uv = {std::clamp((proj_px.x - m_x) / std::max(m_w, 1.0f), 0.02f, 0.98f),
                                                 std::clamp((proj_px.y - m_y) / std::max(m_h, 1.0f), 0.02f, 0.98f)};
                }
            } else if (camera_rig.auto_focus) {
                // Continuous Center-Frame IMAX Auto-Focus (AF-C)!
                f32 af_d = camera_rig.target_focus_distance;
                Vec3 af_p = camera_rig.focus_world_pos;
                std::string af_nm;
                if (raycast_focus_point(m_x + m_w * 0.5f, m_y + m_h * 0.5f, af_d, af_p, af_nm)) {
                    camera_rig.target_focus_distance = af_d;
                    camera_rig.focus_world_pos = af_p;
                    camera_rig.focus_target_name = af_nm;
                    camera_rig.focus_point_uv = {0.5f, 0.5f};
                }
            }
            // Smooth cinema follow-focus motor rack-focus interpolation (frame-rate independent!)
            const f32 k_af = 1.0f - std::exp(-std::clamp(camera_rig.focus_speed, 1.0f, 20.0f) * (1.0f / 60.0f));
            camera_rig.lens.focus_distance = math::lerp(camera_rig.lens.focus_distance,
                                                        camera_rig.target_focus_distance, k_af);
        }

        // ---- 0a. WP5 UNIFIED FRACTURE WALL: CLICK-TO-BLAST / SHOOT ----
        wall_hover_valid_ = false;
        if (editor_mode && !mesh_edit.active && !rmb && !pointer_over_ui_ &&
            selected >= 0 && selected < static_cast<int>(entities.size()) &&
            entities[static_cast<usize>(selected)].kind == EntityKind::DestructibleWall &&
            wall_tool_mode != 0 && mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h) {
            if (lmb_press) {
                Vec3 ro_w, rd_w;
                screen_ray(mx, my, ro_w, rd_w);
                Vec3 hit_p{};
                if (shoot_fracture_walls(ro_w, rd_w, 80.0f, hit_p)) {
                    apply_fracture_debug_colors(world);
                    world.invalidate_shadows();
                    pointer_over_ui_ = true;
                }
            }
        }

