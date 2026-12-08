    // ============================================================ NOVA STUDIO 1.0 — PHASE 4: FLOATING WINDOWS, WORKSPACES & FROSTED WIND STUDIO
    // Modular FrostEd-style Floating Windows (draggable, collapsible, Z-ordered), Workspace Presets,
    // and Live World Environment & Wind Studio (3D Vector Field + Oscilloscope Graph + Cloth/AquaRT coupling).

    static constexpr int kFloatingWindowCount = 20; // ids 0..19, see floating_window_by_id

    [[nodiscard]] renderer::UiCtx::FloatingWindowState* floating_window_by_id(int id) noexcept {
        if (id == 0) return &win_wind_env_;
        if (id == 1) return &win_view_forces_;
        if (id == 2) return &win_mat_graph_;
        if (id == 3) return &win_rig_studio_;
        if (id == 4) return &win_pawn_studio_;
        if (id == 5) return &win_hdri_studio_;
        if (id == 6) return &win_fracture_studio_;
        if (id == 7) return &win_grid_box_studio_;
        if (id == 8) return &win_retopo_;
        if (id == 9) return &win_actor_studio_;
        if (id == 10) return &win_navmesh_;
        if (id == 11) return &win_export_game_;
        if (id == 12) return &win_game_ui_studio_;
        if (id == 13) return &win_explosion_studio_;
        if (id == 14) return &win_level_wiring_;
        if (id == 15) return &win_profiler_debugger_;
        if (id == 16) return &win_particle_fx_studio_;
        if (id == 17) return &win_cutscene_sequencer_;
        if (id == 18) return &win_localization_studio_;
        if (id == 19) return &win_world_streaming_;
        return nullptr;
    }

    [[nodiscard]] const renderer::UiCtx::FloatingWindowState* floating_window_by_id(int id) const noexcept {
        if (id == 0) return &win_wind_env_;
        if (id == 1) return &win_view_forces_;
        if (id == 2) return &win_mat_graph_;
        if (id == 3) return &win_rig_studio_;
        if (id == 4) return &win_pawn_studio_;
        if (id == 5) return &win_hdri_studio_;
        if (id == 6) return &win_fracture_studio_;
        if (id == 7) return &win_grid_box_studio_;
        if (id == 8) return &win_retopo_;
        if (id == 9) return &win_actor_studio_;
        if (id == 10) return &win_navmesh_;
        if (id == 11) return &win_export_game_;
        if (id == 12) return &win_game_ui_studio_;
        if (id == 13) return &win_explosion_studio_;
        if (id == 14) return &win_level_wiring_;
        if (id == 15) return &win_profiler_debugger_;
        if (id == 16) return &win_particle_fx_studio_;
        if (id == 17) return &win_cutscene_sequencer_;
        if (id == 18) return &win_localization_studio_;
        if (id == 19) return &win_world_streaming_;
        return nullptr;
    }

    [[nodiscard]] std::string chrome_tab_label(int id) const {
        if (id == 0) return "Wind Studio";
        if (id == 1) return "View / Forces";
        if (id == 2) {
            if (mat_graph_.studio_tab == 0 && !mat_graph_.model_name.empty()) {
                return "3D: " + mat_graph_.model_name;
            }
            return mat_graph_.name.empty() ? "Material Graph" : ("Mat: " + mat_graph_.name);
        }
        if (id == 3) return rig_studio_.model_name.empty() ? "RigForge" : ("Rig: " + rig_studio_.model_name);
        if (id == 4) return "Pawn Studio";
        if (id == 5) return "HDRI Studio";
        if (id == 6) return "Fracture Studio";
        if (id == 7) return "Grid Material Box";
        if (id == 8) return "Smart Retopo";
        if (id == 9) return actor_studio_.asset.name.empty() ? "Actor Studio" : ("Actor: " + actor_studio_.asset.name);
        if (id == 10) return "AI NavMesh";
        if (id == 11) return "Export Game";
        if (id == 12) return "Game UI Studio";
        if (id == 13) return "Explosion Studio";
        if (id == 14) return "Level Wiring";
        if (id == 15) return "Profiler & Debug";
        if (id == 16) return "Particle FX";
        if (id == 17) return "Cutscene";
        if (id == 18) return "Localization";
        if (id == 19) return "World Streaming";
        return "Window";
    }

    [[nodiscard]] renderer::UiIcon chrome_tab_icon(int id) const noexcept {
        if (id == 0) return renderer::UiIcon::Cloud;
        if (id == 1) return renderer::UiIcon::Physics;
        if (id == 2) return (mat_graph_.studio_tab == 0) ? renderer::UiIcon::Cube : renderer::UiIcon::Material;
        if (id == 4) return renderer::UiIcon::Gamepad;
        if (id == 5) return renderer::UiIcon::Sun;
        if (id == 6) return renderer::UiIcon::Cube;
        if (id == 7) return renderer::UiIcon::Cube;
        if (id == 8) return renderer::UiIcon::Grid;
        if (id == 9) return renderer::UiIcon::Layers;
        if (id == 10) return renderer::UiIcon::Grid;
        if (id == 11) return renderer::UiIcon::Build;
        if (id == 12) return renderer::UiIcon::Layers;
        if (id == 13) return renderer::UiIcon::Sun;
        if (id == 14) return renderer::UiIcon::Grid;
        if (id == 15) return renderer::UiIcon::Render;
        if (id == 16) return renderer::UiIcon::Sun;
        if (id == 17) return renderer::UiIcon::Camera;
        if (id == 18) return renderer::UiIcon::Layers;
        if (id == 19) return renderer::UiIcon::Grid;
        return renderer::UiIcon::Build;
    }

    [[nodiscard]] Vec4 chrome_tab_accent(int /*id*/) const noexcept {
        return renderer::kNovaStudioTheme.accent;
    }

    void dock_window_as_tab(int id, bool enable_split) {
        auto* w = floating_window_by_id(id);
        if (!w) return;
        w->open = true;
        w->minimized = false;
        w->docked = true;
        w->dragging = false;
        w->resize_mask = 0;
        w->req_dock_tab = false;
        w->req_dock_split = false;
        if (std::find(chrome_tab_order_.begin(), chrome_tab_order_.end(), id) == chrome_tab_order_.end()) {
            chrome_tab_order_.push_back(id);
        }
        active_dock_tab_ = id;
        dock_split_mode_ = enable_split;
        viewport_maximized = false;
    }

    void undock_window_to_float(int id, f32 spawn_x, f32 spawn_y, bool start_drag = false) {
        auto* w = floating_window_by_id(id);
        if (!w) return;
        w->docked = false;
        w->embedded_active = false;
        w->minimized = false;
        w->x = spawn_x;
        w->y = spawn_y;
        w->placed = true;
        w->w = std::clamp(w->w, 340.0f, 820.0f);
        w->h = std::clamp(w->h, 280.0f, 540.0f);
        w->z_order = ++floating_z_counter_;
        if (start_drag) {
            w->dragging = true;
            w->drag_offset = {w->w * 0.35f, 14.0f};
        }
        if (active_dock_tab_ == id) {
            active_dock_tab_ = -1;
            for (int tid : chrome_tab_order_) {
                if (const auto* tw = floating_window_by_id(tid); tw && tw->open && tw->docked) {
                    active_dock_tab_ = tid;
                    break;
                }
            }
        }
    }

    void exit_dock_tab_isolate(bool restore_panels = true) {
        if (!dock_tab_isolated_) return;
        dock_tab_isolated_ = false;
        if (restore_panels) {
            left_panel_open = iso_saved_left_;
            right_panel_open = iso_saved_right_;
            content_browser_open = iso_saved_cb_;
            dock_split_mode_ = iso_saved_split_;
        }
    }

    void toggle_dock_tab_isolate() {
        if (dock_tab_isolated_) {
            exit_dock_tab_isolate(true);
            toast("Restored Studio Panels");
            return;
        }
        if (active_dock_tab_ < 0) return;
        iso_saved_left_ = left_panel_open;
        iso_saved_right_ = right_panel_open;
        iso_saved_cb_ = content_browser_open;
        iso_saved_split_ = dock_split_mode_;
        dock_tab_isolated_ = true;
        viewport_maximized = false;
        dock_split_mode_ = false;
        left_panel_open = false;
        right_panel_open = false;
        content_browser_open = false;
        toast("Isolated Tab: " + chrome_tab_label(active_dock_tab_) + "  (Click Isolate again to restore)");
    }

    void close_dock_tab(int id) {
        auto* w = floating_window_by_id(id);
        if (!w) return;
        w->open = false;
        w->docked = false;
        w->embedded_active = false;
        w->dragging = false;
        w->resize_mask = 0;
        if (active_dock_tab_ == id) {
            active_dock_tab_ = -1;
            for (int tid : chrome_tab_order_) {
                if (const auto* tw = floating_window_by_id(tid); tw && tw->open && tw->docked) {
                    active_dock_tab_ = tid;
                    break;
                }
            }
            if (active_dock_tab_ < 0 && dock_tab_isolated_) {
                exit_dock_tab_isolate(true);
            }
        }
    }

    // One workspace = one tool set: switching workspace closes every docked tool tab (Material Graph, Pawn Studio,
    // RigForge, HDRI ...) so stale tabs never pile up next to the Viewport. Floating windows are left alone.
    void close_docked_tools() {
        for (int id = 0; id < kFloatingWindowCount; ++id) {
            const auto* w = floating_window_by_id(id);
            if (w && w->open && w->docked) close_dock_tab(id);
        }
        active_dock_tab_ = -1;
    }

    void cycle_chrome_tab(int dir) {
        std::vector<int> list;
        list.push_back(-1); // Viewport tab
        for (int tid : chrome_tab_order_) {
            if (const auto* tw = floating_window_by_id(tid); tw && tw->open && tw->docked) {
                list.push_back(tid);
            }
        }
        if (list.size() <= 1u) return;
        int cur_idx = 0;
        for (usize i = 0; i < list.size(); ++i) {
            if (list[i] == active_dock_tab_) { cur_idx = static_cast<int>(i); break; }
        }
        const int next_idx = (cur_idx + dir + static_cast<int>(list.size())) % static_cast<int>(list.size());
        active_dock_tab_ = list[static_cast<usize>(next_idx)];
        toast(active_dock_tab_ < 0 ? "Tab -> 3D Viewport" : ("Tab -> " + chrome_tab_label(active_dock_tab_)));
    }

    // First open of a floating tool: fit it inside the 3D viewport instead of a fixed screen position.
    // Small palettes go to the viewport's top-right corner (scene centre stays visible), big tools are centred.
    void place_floating_window_first_time(renderer::UiCtx::FloatingWindowState& w, f32 sc, f32 work_top,
                                          f32 screen_w, f32 screen_h) {
        if (w.placed || w.docked) return;
        Vec4 area = main_viewport_rect;
        if (area.z < 160.0f * sc || area.w < 120.0f * sc) {
            area = Vec4{6.0f * sc, work_top, screen_w - 12.0f * sc, screen_h - work_top - 30.0f * sc};
        }
        const f32 margin = 12.0f * sc;
        const f32 pw = std::min(w.w * sc, area.z * 0.92f);
        const f32 ph = std::min(w.h * sc, area.w * 0.92f);
        w.w = std::max(pw / sc, w.min_w);
        w.h = std::max(ph / sc, w.min_h);
        const bool palette = (pw * ph) < (area.z * area.w * 0.22f);
        if (palette) {
            w.x = area.x + area.z - w.w * sc - margin;
            w.y = area.y + margin;
        } else {
            w.x = area.x + (area.z - w.w * sc) * 0.5f;
            w.y = area.y + (area.w - w.h * sc) * 0.5f;
        }
        w.placed = true;
    }

    // ---- Studio layout persistence (dock sizes, panel visibility, UI scale, floating window rects)
    [[nodiscard]] std::filesystem::path studio_layout_file() const {
        const auto recent = recent_projects_file();
        return recent.empty() ? std::filesystem::path{} : recent.parent_path() / "studio-layout.ini";
    }

    [[nodiscard]] nova::editor::LayoutStore capture_studio_layout() const {
        nova::editor::LayoutStore st = layout_store_; // keeps keys written by newer builds
        st.set_f32("ui.scale_pref", ui_scale_pref_);
        st.set_f32("dock.left_w", dock_left_w);
        st.set_f32("dock.right_w", dock_right_w);
        st.set_f32("dock.bottom_h", dock_bottom_h);
        st.set_f32("dock.split_ratio", dock_split_ratio_);
        st.set_f32("dock.quad_split_x", quad_split_x);
        st.set_f32("dock.quad_split_y", quad_split_y);
        st.set_bool("dock.split_mode", dock_split_mode_);
        st.set_bool("panel.left_open", left_panel_open);
        st.set_bool("panel.right_open", right_panel_open);
        st.set_bool("panel.content_open", content_browser_open);
        st.set_bool("feature.actor_graph_wiring_v2", actor_graph_wiring_);
        for (int id = 0; id < kFloatingWindowCount; ++id) {
            const auto* w = floating_window_by_id(id);
            if (!w || !w->placed || w->docked) continue;
            const std::string k = "win." + std::to_string(id) + ".";
            st.set_f32(k + "x", w->x);
            st.set_f32(k + "y", w->y);
            st.set_f32(k + "w", w->w);
            st.set_f32(k + "h", w->h);
        }
        return st;
    }

    void restore_studio_layout() {
        layout_restored_ = true;
        const auto path = studio_layout_file();
        if (path.empty() || !layout_store_.load(path)) return;
        const auto& st = layout_store_;
        if (auto v = st.get_f32("ui.scale_pref")) ui_scale_pref_ = std::clamp(*v, 0.5f, 2.5f);
        if (auto v = st.get_f32("dock.left_w")) dock_left_w = std::clamp(*v, 180.0f, 520.0f);
        if (auto v = st.get_f32("dock.right_w")) dock_right_w = std::clamp(*v, 260.0f, 640.0f);
        if (auto v = st.get_f32("dock.bottom_h")) dock_bottom_h = std::clamp(*v, 120.0f, 520.0f);
        if (auto v = st.get_f32("dock.split_ratio")) dock_split_ratio_ = std::clamp(*v, 0.28f, 0.76f);
        if (auto v = st.get_f32("dock.quad_split_x")) quad_split_x = std::clamp(*v, 0.20f, 0.80f);
        if (auto v = st.get_f32("dock.quad_split_y")) quad_split_y = std::clamp(*v, 0.20f, 0.80f);
        if (auto v = st.get_bool("dock.split_mode")) dock_split_mode_ = *v;
        if (auto v = st.get_bool("panel.left_open")) left_panel_open = *v;
        if (auto v = st.get_bool("panel.right_open")) right_panel_open = *v;
        if (auto v = st.get_bool("panel.content_open")) content_browser_open = *v;
        if (auto v = st.get_bool("feature.actor_graph_wiring_v2")) actor_graph_wiring_ = *v; // v1 key ignored: new default
        for (int id = 0; id < kFloatingWindowCount; ++id) {
            auto* w = floating_window_by_id(id);
            if (!w) continue;
            const std::string k = "win." + std::to_string(id) + ".";
            const auto x = st.get_f32(k + "x");
            const auto y = st.get_f32(k + "y");
            const auto ww = st.get_f32(k + "w");
            const auto hh = st.get_f32(k + "h");
            if (!x || !y || !ww || !hh) continue;
            // begin_floating_window clamps to the current screen, so a smaller monitor is safe.
            w->x = *x;
            w->y = *y;
            w->w = std::max(*ww, w->min_w);
            w->h = std::max(*hh, w->min_h);
            w->placed = true;
        }
        layout_last_saved_ = capture_studio_layout().serialize();
    }

    // Cheap: compares the serialized layout every 2 s and writes only when something changed.
    void autosave_studio_layout() {
        if (!layout_restored_ || ui_time_sec_ - layout_save_check_t_ < 2.0) return;
        layout_save_check_t_ = ui_time_sec_;
        const auto st = capture_studio_layout();
        std::string text = st.serialize();
        if (text == layout_last_saved_) return;
        const auto path = studio_layout_file();
        if (!path.empty() && st.save(path)) {
            layout_store_ = st;
            layout_last_saved_ = std::move(text);
        }
    }

    [[nodiscard]] bool pointer_over_floating_window(f32 px, f32 py, f32 sc) const noexcept {
        return win_wind_env_.contains(px, py, sc) || win_view_forces_.contains(px, py, sc) ||
               win_mat_graph_.contains(px, py, sc) || win_rig_studio_.contains(px, py, sc) ||
               win_pawn_studio_.contains(px, py, sc) || win_hdri_studio_.contains(px, py, sc) ||
               win_fracture_studio_.contains(px, py, sc) || win_grid_box_studio_.contains(px, py, sc) ||
               win_retopo_.contains(px, py, sc) || win_actor_studio_.contains(px, py, sc) ||
               win_navmesh_.contains(px, py, sc) || win_export_game_.contains(px, py, sc) ||
               win_game_ui_studio_.contains(px, py, sc) || win_explosion_studio_.contains(px, py, sc) ||
               win_level_wiring_.contains(px, py, sc) || win_profiler_debugger_.contains(px, py, sc) ||
               win_particle_fx_studio_.contains(px, py, sc) || win_cutscene_sequencer_.contains(px, py, sc) ||
               win_localization_studio_.contains(px, py, sc) || win_world_streaming_.contains(px, py, sc);
    }

    [[nodiscard]] static const char* workspace_name(WorkspacePreset p) noexcept {
        switch (p) {
            case WorkspacePreset::LookDevLighting: return "LookDev";
            case WorkspacePreset::LevelDesignCad:  return "Level CAD";
            case WorkspacePreset::Modeling3D:      return "Modeling";
            case WorkspacePreset::AudioFxSim:      return "Audio & FX";
            case WorkspacePreset::DefaultStudio:
            default:                               return "Default";
        }
    }

    void apply_workspace_preset(WorkspacePreset p, renderer::WorldRenderer& world, const renderer::Camera& cam) {
        active_workspace = p;
        workspace_mode_ = 0;
        exit_dock_tab_isolate(false);
        close_docked_tools();
        viewport_maximized = false;
        if (p != WorkspacePreset::Modeling3D && mesh_edit.active) {
            exit_mesh_edit_mode();
        }
        switch (p) {
            case WorkspacePreset::DefaultStudio:
                left_panel_open = true;
                right_panel_open = true;
                content_browser_open = true;
                show_output_log = false;
                viewport_layout = ViewportLayout::Single;
                inspector_tab = InspectorTab::Object;
                active_rail_tab = 0;
                inspect_sky = false;
                inspect_camera = false;
                win_wind_env_.open = false;
                win_view_forces_.open = false;
                wind_env.show_wind_field = false;
                break;
            case WorkspacePreset::LookDevLighting:
                left_panel_open = true;
                right_panel_open = true;
                content_browser_open = false;
                viewport_layout = ViewportLayout::Single;
                inspector_tab = InspectorTab::Lighting;
                active_rail_tab = 6;
                inspect_sky = true;
                inspect_camera = false;
                win_wind_env_.open = true;
                win_wind_env_.z_order = ++floating_z_counter_;
                win_view_forces_.open = false;
                break;
            case WorkspacePreset::LevelDesignCad:
                left_panel_open = true;
                right_panel_open = true;
                content_browser_open = true;
                show_output_log = false;
                viewport_layout = ViewportLayout::Quad4;
                surface_snap_enabled = true;
                inspector_tab = InspectorTab::Object;
                active_rail_tab = 0;
                inspect_sky = false;
                inspect_camera = false;
                win_wind_env_.open = false;
                win_view_forces_.open = false;
                break;
            case WorkspacePreset::Modeling3D: {
                left_panel_open = false;
                right_panel_open = true;
                content_browser_open = false;
                viewport_layout = ViewportLayout::Single;
                const Vec3 fwd = math::normalize(cam.target - cam.position);
                if (!mesh_edit.active) enter_mesh_edit_mode(world, cam.position + fwd * 6.0f);
                inspector_tab = InspectorTab::Model;
                active_rail_tab = 3;
                win_wind_env_.open = false;
                win_view_forces_.open = false;
                break;
            }
            case WorkspacePreset::AudioFxSim:
                left_panel_open = true;
                right_panel_open = true;
                content_browser_open = false;
                viewport_layout = ViewportLayout::Single;
                inspector_tab = InspectorTab::Physics;
                active_rail_tab = 5;
                inspect_sky = false;
                inspect_camera = false;
                show_audio_debug = true;
                wind_env.show_wind_field = true;
                wind_env.show_wind_graph = true;
                win_wind_env_.open = true;
                win_wind_env_.z_order = ++floating_z_counter_;
                win_view_forces_.open = true;
                win_view_forces_.z_order = ++floating_z_counter_;
                break;
        }
        toast(std::format("Workspace: {}", workspace_name(p)));
    }

    // ---- Real-Time Procedural Multi-Octave Wind & Spatial Turbulence Field (O(1) per query!)
    [[nodiscard]] Vec3 sample_wind_vector(const Vec3& pos) const noexcept {
        const f32 rad = math::radians(wind_env.direction_deg);
        const Vec3 base_dir{std::cos(rad), 0.0f, std::sin(rad)};
        const Vec3 perp{-base_dir.z, 0.0f, base_dir.x};
        const f32 t = wind_sim_time_;
        const f32 sc_t = std::max(wind_env.turbulence_scale, 0.05f);

        // Traveling macro gust wave along wind heading + micro flutter
        const f32 phase_along = (pos.x * base_dir.x + pos.z * base_dir.z) * (0.18f * sc_t)
                              - t * (1.25f * wind_env.variation_rate);
        const f32 macro_gust = 0.5f + 0.5f * std::sin(phase_along) * std::cos(phase_along * 0.43f + t * 0.7f);
        const f32 micro_flut = std::sin(pos.x * 1.1f * sc_t + t * 7.5f) * std::cos(pos.z * 1.1f * sc_t - t * 6.2f);

        const f32 gust_factor = std::max(0.05f, 1.0f + (macro_gust - 0.35f) * 0.55f * wind_env.variation_mult
                                                     + micro_flut * wind_env.micro_variation * 2.0f);
        const f32 spd = wind_env.strength * gust_factor;

        // Spatial lateral curl turbulence
        const f32 curl = std::sin((pos.x * 0.27f - pos.z * 0.19f) * sc_t + t * 1.6f)
                       * (wind_env.turbulence_mult * 0.025f);
        const f32 lift = std::cos((pos.x * 0.21f + pos.z * 0.31f) * sc_t - t * 1.9f)
                       * (wind_env.turbulence_mult * 0.008f);

        return (base_dir + perp * curl + Vec3{0.0f, lift, 0.0f}) * spd;
    }

    void step_wind_environment(f32 dt) noexcept {
        const f32 safe_dt = std::clamp(dt, 0.001f, 0.05f);
        wind_sim_time_ += safe_dt;

        const Vec3 w_origin = sample_wind_vector({0.0f, 1.0f, 0.0f});
        const Vec3 w_gust   = sample_wind_vector({3.5f, 1.0f, -2.5f});
        wind_live_speed_ = math::length(w_origin);
        wind_live_gust_  = std::max(wind_live_speed_, math::length(w_gust));

        // 30 Hz ring buffer for the live FrostEd Wind Oscilloscope Graph!
        wind_hist_accum_ += safe_dt;
        if (wind_hist_accum_ >= (1.0f / 30.0f)) {
            wind_hist_accum_ = 0.0f;
            wind_hist_speed_[wind_hist_head_] = wind_live_speed_;
            wind_hist_gust_[wind_hist_head_]  = wind_live_gust_;
            wind_hist_head_ = (wind_hist_head_ + 1u) % static_cast<u32>(wind_hist_speed_.size());
        }

        // Note: Per-cloth 3D wind field sampling now runs per-entity inside step_live_simulations()!

        // Live-couple wind into AquaRT Water waves (when Wind Window or Wind Field is active & enabled!)
        if (wind_env.drive_water && (win_wind_env_.open || wind_env.show_wind_field)) {
            if (!wind_water_base_captured_) {
                wind_water_base_height_ = water_settings.wave_height;
                wind_water_base_chop_ = water_settings.choppiness;
                wind_water_base_captured_ = true;
            }
            const f32 norm_w = std::clamp(wind_live_speed_ / 60.0f, 0.0f, 1.8f);
            water_settings.wave_height = std::clamp(wind_water_base_height_ * (0.65f + norm_w * 1.45f), 0.005f, 0.55f);
            water_settings.choppiness  = std::clamp(wind_water_base_chop_  * (0.70f + norm_w * 0.90f), 0.15f, 1.60f);
        }
    }

    // ---- 3D Wind Vector Field + Force Bounds + Live FrostEd Oscilloscope Graph + Cloth Pin Handles Overlay!
    void draw_3d_wind_overlays(renderer::UiOverlay& ui, const renderer::Camera& cam, const Mat4& vp,
                               f32 m_x, f32 m_y, f32 m_w, f32 m_h, f32 sc) const {
        if (m_w < 32.0f || m_h < 32.0f) return;
        const bool want_field  = wind_env.show_wind_field;
        const bool want_bounds = wind_env.show_force_bounds;
        const bool want_graph  = wind_env.show_wind_graph && (win_wind_env_.open || win_view_forces_.open || want_field);
        const bool want_cloth_pins = cloth_show_pins_ && selected >= 0 &&
                                     selected < static_cast<int>(entities.size()) &&
                                     entities[static_cast<usize>(selected)].visible &&
                                     entities[static_cast<usize>(selected)].kind == EntityKind::Cloth &&
                                     entities[static_cast<usize>(selected)].guid == cloth_active_guid_;
        if (!want_field && !want_bounds && !want_graph && !want_cloth_pins) return;

        ui.push_clip(m_x, m_y, m_w, m_h);

        const Vec3 cam_fwd = math::normalize(cam.target - cam.position);
        const f32 z_clip = std::max(cam.z_near + 0.05f, 0.15f);
        auto proj_pt = [&](const Vec3& p, Vec2& out) -> bool {
            const Vec4 clip = vp * Vec4{p.x, p.y, p.z, 1.0f};
            if (clip.w <= 0.05f) return false;
            const f32 inv_w = 1.0f / clip.w;
            out.x = m_x + (clip.x * inv_w * 0.5f + 0.5f) * m_w;
            out.y = m_y + (clip.y * inv_w * 0.5f + 0.5f) * m_h;
            return true;
        };
        auto line_3d = [&](Vec3 a, Vec3 b, f32 thick, const Vec4& col) {
            const f32 da = math::dot(a - cam.position, cam_fwd) - z_clip;
            const f32 db = math::dot(b - cam.position, cam_fwd) - z_clip;
            if (da < 0.0f && db < 0.0f) return;
            if (da < 0.0f) a = a + (b - a) * ((-da) / std::max(db - da, 1e-5f));
            else if (db < 0.0f) b = b + (a - b) * ((-db) / std::max(da - db, 1e-5f));
            Vec2 pa{}, pb{};
            if (proj_pt(a, pa) && proj_pt(b, pb)) ui.line(pa.x, pa.y, pb.x, pb.y, thick, col);
        };

        // ---- Selected Cloth: Glowing Pin Anchor Handles + Live 3D Wind Direction Arrow!
        if (want_cloth_pins) {
            const auto& ce = entities[static_cast<usize>(selected)];
            const auto& cpos = cloth_sim_.positions();
            const auto& cpin = cloth_sim_.pinned_nodes();
            const Mat4 model = ce.model_matrix();
            const usize n = std::min(cpos.size(), cpin.size());
            for (usize i = 0; i < n; ++i) {
                if (cpin[i] == 0u) continue;
                const Vec4 wp4 = model * Vec4{cpos[i].x, cpos[i].y, cpos[i].z, 1.0f};
                const Vec3 wp{wp4.x, wp4.y, wp4.z};
                Vec2 sp{};
                if (!proj_pt(wp, sp)) continue;
                const f32 r = 5.5f * sc;
                ui.rect_rounded(sp.x - r - 2.0f * sc, sp.y - r - 2.0f * sc,
                                (r + 2.0f * sc) * 2.0f, (r + 2.0f * sc) * 2.0f,
                                r + 2.0f * sc, {0.10f, 0.72f, 1.00f, 0.28f}, {0.33f, 0.85f, 1.00f, 0.90f}, 1.3f * sc);
                ui.rect_rounded(sp.x - r * 0.55f, sp.y - r * 0.55f,
                                r * 1.1f, r * 1.1f, r * 0.55f,
                                {0.98f, 0.82f, 0.34f, 1.0f}, {0.06f, 0.08f, 0.12f, 0.95f}, 1.0f * sc);
            }
            // 3D Wind indicator arrow floating cleanly above the cloth center
            if (cloth_cfg.wind_strength > 0.05f && math::length(cloth_cfg.wind) > 1e-3f) {
                const Vec3 wdir = math::normalize(cloth_cfg.wind);
                const f32 wlen = std::clamp(0.45f + cloth_cfg.wind_strength * 0.22f, 0.45f, 1.55f);
                const Vec3 a0 = ce.position + Vec3{0.0f, 0.75f, 0.0f} - wdir * (wlen * 0.5f);
                const Vec3 a1 = a0 + wdir * wlen;
                line_3d(a0, a1, 2.4f * sc, {0.33f, 0.82f, 1.00f, 0.92f});
                Vec3 side = math::cross(wdir, Vec3{0.0f, 1.0f, 0.0f});
                if (math::length(side) < 1e-3f) side = Vec3{1.0f, 0.0f, 0.0f};
                else side = math::normalize(side);
                const Vec3 head = a1 - wdir * 0.18f;
                line_3d(a1, head + side * 0.11f, 2.2f * sc, {0.33f, 0.82f, 1.00f, 0.92f});
                line_3d(a1, head - side * 0.11f, 2.2f * sc, {0.33f, 0.82f, 1.00f, 0.92f});
            }
        }

        // Anchor grid smoothly around camera look-ahead on the ground
        const Vec3 anchor_raw = cam.position + Vec3{cam_fwd.x, 0.0f, cam_fwd.z} * 7.0f;
        const f32 spacing = 1.65f;
        const f32 ax0 = std::round(anchor_raw.x / spacing) * spacing;
        const f32 az0 = std::round(anchor_raw.z / spacing) * spacing;
        constexpr int kHalf = 6; // 13x13 = 169 live animated 3D wind vectors!

        if (want_field) {
            for (int gz = -kHalf; gz <= kHalf; ++gz) {
                for (int gx = -kHalf; gx <= kHalf; ++gx) {
                    const f32 wx = ax0 + static_cast<f32>(gx) * spacing;
                    const f32 wz = az0 + static_cast<f32>(gz) * spacing;
                    const f32 wy = ground_height_at(wx, wz) + 0.42f;
                    const Vec3 p0{wx, wy, wz};
                    const Vec3 wv = sample_wind_vector(p0);
                    const f32 spd = math::length(wv);
                    if (spd < 0.25f) continue;

                    const Vec3 dir = wv * (1.0f / spd);
                    const f32 arrow_len = std::clamp(0.28f + spd * 0.022f, 0.28f, 1.45f);
                    const Vec3 p1 = p0 + dir * arrow_len;
                    const f32 dist_fade = 1.0f - std::clamp(std::hypot(static_cast<f32>(gx), static_cast<f32>(gz)) / (static_cast<f32>(kHalf) + 1.5f), 0.0f, 0.85f);

                    // FrostEd thermal speed ramp: Emerald (calm) -> Amber/Yellow (breeze) -> Crimson Red (gale/storm)!
                    const f32 heat = std::clamp(spd / 55.0f, 0.0f, 1.0f);
                    Vec4 col;
                    if (heat < 0.5f) {
                        const f32 u = heat * 2.0f;
                        col = {math::lerp(0.20f, 0.98f, u), math::lerp(0.88f, 0.84f, u), math::lerp(0.46f, 0.16f, u), 0.88f * dist_fade};
                    } else {
                        const f32 u = (heat - 0.5f) * 2.0f;
                        col = {math::lerp(0.98f, 0.98f, u), math::lerp(0.84f, 0.20f, u), math::lerp(0.16f, 0.18f, u), 0.92f * dist_fade};
                    }

                    line_3d(p0, p1, 1.65f * sc, col);
                    // Crisp 3D arrowhead chevrons
                    const Vec3 side = math::normalize(Vec3{-dir.z, 0.0f, dir.x + 1e-5f});
                    const Vec3 tip_base = p1 - dir * (arrow_len * 0.28f);
                    line_3d(p1, tip_base + side * (arrow_len * 0.13f), 1.45f * sc, col);
                    line_3d(p1, tip_base - side * (arrow_len * 0.13f), 1.45f * sc, col);
                }
            }
        }

        if (want_bounds) {
            const f32 span = static_cast<f32>(kHalf) * spacing;
            const f32 y0 = ground_height_at(ax0, az0) + 0.08f;
            const f32 y1 = y0 + 5.0f;
            const Vec3 c[8] = {
                {ax0 - span, y0, az0 - span}, {ax0 + span, y0, az0 - span},
                {ax0 + span, y0, az0 + span}, {ax0 - span, y0, az0 + span},
                {ax0 - span, y1, az0 - span}, {ax0 + span, y1, az0 - span},
                {ax0 + span, y1, az0 + span}, {ax0 - span, y1, az0 + span},
            };
            const Vec4 bcol{0.24f, 0.82f, 1.0f, 0.58f};
            for (int k = 0; k < 4; ++k) {
                line_3d(c[k], c[(k + 1) % 4], 1.4f * sc, bcol);
                line_3d(c[4 + k], c[4 + (k + 1) % 4], 1.2f * sc, bcol);
                line_3d(c[k], c[4 + k], 1.2f * sc, bcol);
            }
        }

        // FrostEd Real-Time Red/Yellow Wind Oscilloscope Graph (top-left of 3D viewport, zero clutter!)
        if (want_graph) {
            const f32 gw = std::min(260.0f * sc, m_w * 0.36f);
            const f32 gh = 112.0f * sc;
            const f32 gx0 = m_x + 12.0f * sc;
            const f32 gy0 = m_y + 46.0f * sc;
            ui.rect_rounded(gx0, gy0, gw, gh, 7.0f * sc, renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.78f),
                            Vec4{0.88f, 0.24f, 0.24f, 0.45f}, 1.0f * sc);

            ui.text(gx0 + 8.0f * sc, gy0 + 5.0f * sc,
                    std::format("WIND {:.1f} m/s  |  GUST {:.1f}  |  {:.0f} deg",
                                wind_live_speed_, wind_live_gust_, wind_env.direction_deg),
                    10.2f * sc, Vec4{1.0f, 0.90f, 0.42f, 0.98f});

            const f32 px0 = gx0 + 26.0f * sc;
            const f32 py0 = gy0 + 22.0f * sc;
            const f32 pw = gw - 34.0f * sc;
            const f32 ph = gh - 30.0f * sc;
            const f32 max_v = std::max(60.0f, wind_env.strength * 1.6f);

            // Red FrostEd horizontal reference gridlines
            for (int li = 0; li <= 4; ++li) {
                const f32 frac = static_cast<f32>(li) / 4.0f;
                const f32 ly = py0 + ph * (1.0f - frac);
                ui.line(px0, ly, px0 + pw, ly, 1.0f * sc, Vec4{0.92f, 0.22f, 0.22f, li == 0 ? 0.55f : 0.28f});
                ui.text(gx0 + 5.0f * sc, ly - 5.0f * sc, std::format("{:.0f}", max_v * frac),
                        8.8f * sc, Vec4{0.95f, 0.36f, 0.36f, 0.85f});
            }

            // Dual scrolling waveforms (Gust Peak in crimson/amber + Live Speed in bright yellow!)
            const usize n = wind_hist_speed_.size();
            for (usize i = 1; i < n; ++i) {
                const usize i0 = (wind_hist_head_ + i - 1u) % n;
                const usize i1 = (wind_hist_head_ + i) % n;
                const f32 x0 = px0 + (static_cast<f32>(i - 1u) / static_cast<f32>(n - 1u)) * pw;
                const f32 x1 = px0 + (static_cast<f32>(i)      / static_cast<f32>(n - 1u)) * pw;
                const f32 g0 = py0 + ph * (1.0f - std::clamp(wind_hist_gust_[i0]  / max_v, 0.0f, 1.0f));
                const f32 g1 = py0 + ph * (1.0f - std::clamp(wind_hist_gust_[i1]  / max_v, 0.0f, 1.0f));
                const f32 s0 = py0 + ph * (1.0f - std::clamp(wind_hist_speed_[i0] / max_v, 0.0f, 1.0f));
                const f32 s1 = py0 + ph * (1.0f - std::clamp(wind_hist_speed_[i1] / max_v, 0.0f, 1.0f));
                ui.line(x0, g0, x1, g1, 1.2f * sc, Vec4{0.98f, 0.34f, 0.24f, 0.78f});
                ui.line(x0, s0, x1, s1, 1.6f * sc, Vec4{0.98f, 0.92f, 0.26f, 0.96f});
            }
        }

        ui.pop_clip();
    }

    // ---- Draw All Open Floating Windows in True Z-Order (drawn above docked panels, below top dropdown menus!)
    void draw_floating_windows(renderer::UiCtx& uictx, renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                               const platform::Input& input, const renderer::Camera& cam, f32 sc, bool lmb_dbl = false) {
        if (!editor_mode && play_fullscreen) {
            // Keep the Profiler & Logic Debugger interactive during Fullscreen Play when paused at a breakpoint or unlocked!
            if (win_profiler_debugger_.open && (debug_paused_ || !play_mouse_captured)) {
                win_profiler_debugger_.docked = false;
                win_profiler_debugger_.embedded_active = false;
                draw_profiler_debugger_window(uictx, ui, input, sc, true, lmb_dbl);
            }
            return;
        }
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;

        // Process 1-click Dock/Split buttons + Magnetic Drag-to-Dock onto Chrome Tab Strip!
        int prev_mag = magnetic_dock_win_id_;
        magnetic_dock_win_id_ = -1;
        for (int id = 0; id < kFloatingWindowCount; ++id) {
            auto* w = floating_window_by_id(id);
            if (!w || !w->open) continue;
            if (w->req_dock_tab) {
                dock_window_as_tab(id, false);
                toast("Docked as Chrome Tab: " + chrome_tab_label(id));
                continue;
            }
            if (w->req_dock_split) {
                dock_window_as_tab(id, true);
                toast("Side-by-Side Split: Viewport + " + chrome_tab_label(id));
                continue;
            }
            if (!w->docked && w->dragging) {
                const bool over_strip = (uictx.mx >= chrome_tab_strip_rect_.x &&
                                         uictx.mx <= chrome_tab_strip_rect_.x + chrome_tab_strip_rect_.z &&
                                         uictx.my >= chrome_tab_strip_rect_.y - 10.0f * sc &&
                                         uictx.my <= chrome_tab_strip_rect_.y + chrome_tab_strip_rect_.w + 18.0f * sc);
                if (over_strip) {
                    magnetic_dock_win_id_ = id;
                }
            }
        }
        // On mouse release while magnetically hovering the Chrome Tab Strip -> snap smoothly into tab!
        if (!uictx.lmb_down && prev_mag >= 0) {
            if (auto* mw = floating_window_by_id(prev_mag); mw && mw->open && !mw->docked) {
                dock_window_as_tab(prev_mag, dock_split_mode_);
                toast("Docked into Chrome Tab Bar: " + chrome_tab_label(prev_mag));
            }
        }

        // Sync embedded_active / embedded_rect for all docked tabs
        const bool docked_pane_visible = !viewport_maximized && (docked_pane_rect_.z > 40.0f) && (docked_pane_rect_.w > 40.0f);
        for (int id = 0; id < kFloatingWindowCount; ++id) {
            if (auto* w = floating_window_by_id(id)) {
                w->embedded_active = (w->open && w->docked && docked_pane_visible && id == active_dock_tab_);
                w->embedded_rect = docked_pane_visible ? docked_pane_rect_ : Vec4{0.0f, 0.0f, 0.0f, 0.0f};
            }
        }

        // Render active docked Chrome tab FIRST (below floating windows), then floating windows ascending by z_order!
        std::vector<int> order;
        order.reserve(static_cast<usize>(kFloatingWindowCount));
        if (active_dock_tab_ >= 0 && docked_pane_visible) {
            if (const auto* dw = floating_window_by_id(active_dock_tab_); dw && dw->open && dw->docked) {
                order.push_back(active_dock_tab_);
            }
        }
        std::vector<int> float_ids;
        for (int id = 0; id < kFloatingWindowCount; ++id) {
            if (!editor_mode) {
                // During PIE, keep floating Profiler & Debugger usable on breakpoint/unlocked mouse without
                // letting unrelated floating editor dialogs cover the live Game Viewport.
                if (id != 15 || !(debug_paused_ || !play_mouse_captured)) continue;
            }
            if (const auto* fw = floating_window_by_id(id); fw && fw->open && !fw->docked) {
                float_ids.push_back(id);
            }
        }
        auto z_of = [&](int id) noexcept -> u32 {
            const auto* w = floating_window_by_id(id);
            return w ? w->z_order : 0u;
        };
        std::sort(float_ids.begin(), float_ids.end(), [&](int a, int b) { return z_of(a) < z_of(b); });
        order.insert(order.end(), float_ids.begin(), float_ids.end());
        u32 max_z = 0u;
        for (int id : float_ids) max_z = std::max(max_z, z_of(id));

        for (int id : float_ids) {
            if (auto* fw = floating_window_by_id(id)) {
                place_floating_window_first_time(*fw, sc, uictx.float_top, uictx.screen_w, uictx.screen_h);
            }
        }

        // Exactly one window owns the mouse: the highest-z window under the cursor (the docked tab counts as the
        // lowest). A press keeps its owner until release, so a drag never jumps into a window it passes over.
        int hover_owner = -1;
        u32 hover_z = 0u;
        for (int id : order) {
            const auto* w = floating_window_by_id(id);
            if (!w || !w->contains(uictx.mx, uictx.my, sc)) continue;
            const u32 z = w->docked ? 0u : w->z_order + 1u;
            if (hover_owner < 0 || z >= hover_z) { hover_owner = id; hover_z = z; }
        }
        if (uictx.lmb_press) float_press_owner_ = hover_owner;
        else if (!uictx.lmb_down) float_press_owner_ = -1;
        const int input_owner = (uictx.lmb_down && !uictx.lmb_press && float_press_owner_ >= 0) ? float_press_owner_
                                                                                                : hover_owner;
        const bool base_blocked = uictx.blocked;
        autosave_studio_layout();

        auto wind_row_slider = [&](u32 sid, std::string_view prop, f32& val, f32 vmin, f32 vmax,
                                   const char* fmt, std::string_view help_desc) {
            const f32 rh = 24.0f * sc;
            const bool hov_row = !uictx.blocked && (uictx.mx >= uictx.x && uictx.mx <= uictx.x + uictx.w &&
                                                    uictx.my >= uictx.y && uictx.my <= uictx.y + rh);
            if (hov_row) {
                wind_help_title_ = std::string(prop);
                wind_help_desc_ = std::string(help_desc);
                ui.rect_rounded(uictx.x - 3.0f * sc, uictx.y, uictx.w + 6.0f * sc, rh, 4.0f * sc,
                                renderer::ui_alpha(renderer::kNovaStudioTheme.selected, 0.55f));
            }
            const f32 lbl_w = uictx.w * 0.48f;
            ui.text(uictx.x + 2.0f * sc, uictx.text_y(uictx.y, rh, 11.2f * sc),
                    renderer::ui_fit_label(ui, prop, 11.2f * sc, lbl_w - 4.0f * sc),
                    11.2f * sc, hov_row ? theme.text : theme.muted_text);

            // Inline FrostEd numeric scrubber + thin horizontal progress track
            const f32 val_w = 52.0f * sc;
            const f32 vx = uictx.x + lbl_w;
            (void)uictx.numeric_field(sid, vx, uictx.y + 1.0f * sc, val_w, rh - 2.0f * sc,
                                      "", theme.accent, val, vmin, vmax, (vmax - vmin) / 220.0f, fmt,
                                      input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_);
            const f32 bx = vx + val_w + 5.0f * sc;
            const f32 bw = std::max(28.0f * sc, (uictx.x + uictx.w) - bx);
            const bool hov_bar = !uictx.blocked && (uictx.mx >= bx && uictx.mx <= bx + bw &&
                                                    uictx.my >= uictx.y && uictx.my <= uictx.y + rh);
            if (hov_bar && uictx.lmb_press) active_slider_id_ = sid + 500u;
            if (!uictx.blocked && active_slider_id_ == sid + 500u && uictx.lmb_down) {
                const f32 frac = std::clamp((uictx.mx - bx) / std::max(bw, 1.0f), 0.0f, 1.0f);
                val = vmin + (vmax - vmin) * frac;
                wind_help_title_ = std::string(prop);
                wind_help_desc_ = std::string(help_desc);
            }
            const f32 frac = std::clamp((val - vmin) / std::max(vmax - vmin, 1e-5f), 0.0f, 1.0f);
            ui.rect_rounded(bx, uictx.y + 4.0f * sc, bw, rh - 8.0f * sc, 3.0f * sc, theme.well, theme.border, 1.0f * sc);
            if (frac > 0.005f) {
                ui.rect_rounded(bx + 1.0f * sc, uictx.y + 5.0f * sc, (bw - 2.0f * sc) * frac, rh - 10.0f * sc,
                                2.0f * sc, renderer::ui_tint(theme.well, theme.accent, 0.55f));
            }
            const f32 thumb_x = bx + 2.0f * sc + (bw - 6.0f * sc) * frac;
            ui.rect_rounded(thumb_x, uictx.y + 3.0f * sc, 4.0f * sc, rh - 6.0f * sc, 2.0f * sc,
                            (hov_bar || active_slider_id_ == sid + 500u) ? theme.text : theme.accent);
            uictx.y += rh + 2.0f * sc;
        };

        for (int wid : order) {
            uictx.blocked = base_blocked || (input_owner >= 0 && wid != input_owner);
            if (wid == 0 && win_wind_env_.open) {
                if (uictx.begin_floating_window(win_wind_env_, "VE_World_Environment — Wind", renderer::UiIcon::Cloud,
                                                theme.accent, floating_z_counter_, win_wind_env_.z_order == max_z,
                                                lmb_dbl, 48.0f)) {
                    // Weather Presets Strip + Live 2D Wind Compass Rose!
                    const f32 comp_r = 22.0f * sc;
                    const f32 comp_cx = uictx.x + uictx.w - comp_r - 4.0f * sc;
                    const f32 comp_cy = uictx.y + comp_r + 2.0f * sc;
                    const f32 pre_w = uictx.w - comp_r * 2.0f - 14.0f * sc;
                    const f32 pw_b = (pre_w - 6.0f * sc) * 0.5f;
                    const f32 ph_b = 22.0f * sc;
                    if (uictx.button_at(uictx.x, uictx.y, pw_b, ph_b, "Calm", wind_env.strength < 8.0f, theme.positive, 10.5f)) {
                        wind_env.strength = 4.0f; wind_env.variation_mult = 0.45f; wind_env.turbulence_mult = 3.0f;
                    }
                    if (uictx.button_at(uictx.x + pw_b + 6.0f * sc, uictx.y, pw_b, ph_b, "Breeze",
                                        wind_env.strength >= 8.0f && wind_env.strength < 30.0f, theme.accent, 10.5f)) {
                        wind_env.strength = 18.0f; wind_env.variation_mult = 1.25f; wind_env.turbulence_mult = 8.0f;
                    }
                    if (uictx.button_at(uictx.x, uictx.y + ph_b + 4.0f * sc, pw_b, ph_b, "Coastal",
                                        wind_env.strength >= 30.0f && wind_env.strength < 62.0f, theme.warning, 10.5f)) {
                        wind_env.strength = 48.0f; wind_env.variation_mult = 1.65f; wind_env.turbulence_mult = 12.0f;
                    }
                    if (uictx.button_at(uictx.x + pw_b + 6.0f * sc, uictx.y + ph_b + 4.0f * sc, pw_b, ph_b, "Storm",
                                        wind_env.strength >= 62.0f, theme.danger, 10.5f)) {
                        wind_env.strength = 82.0f; wind_env.variation_mult = 2.40f; wind_env.variation_rate = 3.2f; wind_env.turbulence_mult = 20.0f;
                    }

                    // Interactive 2D Compass Rose (click/drag around circle to steer WindDirection!)
                    ui.circle_filled(comp_cx, comp_cy, comp_r, theme.well, 24);
                    ui.circle_outline(comp_cx, comp_cy, comp_r, 1.3f * sc, theme.border_strong, 24);
                    const f32 rad = math::radians(wind_env.direction_deg);
                    const Vec2 tip{comp_cx + std::cos(rad) * (comp_r - 4.0f * sc), comp_cy + std::sin(rad) * (comp_r - 4.0f * sc)};
                    ui.line(comp_cx, comp_cy, tip.x, tip.y, 2.2f * sc, theme.accent);
                    ui.circle_filled(tip.x, tip.y, 3.2f * sc, theme.warning, 10);
                    ui.text(comp_cx - 3.5f * sc, comp_cy - comp_r + 1.0f * sc, "N", 8.5f * sc, theme.muted_text);
                    const bool hov_comp = !uictx.blocked && (std::hypot(uictx.mx - comp_cx, uictx.my - comp_cy) <= comp_r + 3.0f * sc);
                    if (hov_comp && uictx.lmb_press) active_slider_id_ = 9801u;
                    if (!uictx.blocked && active_slider_id_ == 9801u && uictx.lmb_down) {
                        f32 ang = math::degrees(std::atan2(uictx.my - comp_cy, uictx.mx - comp_cx));
                        if (ang < 0.0f) ang += 360.0f;
                        wind_env.direction_deg = ang;
                    }
                    uictx.y += comp_r * 2.0f + 10.0f * sc;

                    // General Section (FrostEd VE_VisualTarget exact parameters!)
                    if (uictx.collapsing_section("General", renderer::UiIcon::Sun, sec_wind_general_, theme.accent)) {
                        wind_row_slider(9810u, "WindDirection",             wind_env.direction_deg,  0.0f, 360.0f, "%.1f",
                                        "World compass heading in degrees (0=East, 90=South, 180=West, 270=North).");
                        wind_row_slider(9811u, "WindStrength",              wind_env.strength,       0.0f, 100.0f, "%.1f",
                                        "Base global wind velocity driving 3D vector field, Cloth simulation, and AquaRT water.");
                        wind_row_slider(9812u, "WindVariationMultiplier",   wind_env.variation_mult, 0.0f, 4.0f,   "%.2f",
                                        "Amplitude multiplier for macro gust waves sweeping across the level.");
                        wind_row_slider(9813u, "WindVariationRateMultiplier", wind_env.variation_rate, 0.1f, 5.0f, "%.2f",
                                        "Multiplier for the wind variation rate. Higher values mean faster fluctuations.");
                        wind_row_slider(9814u, "WindMicroVariation",        wind_env.micro_variation, 0.0f, 0.6f,  "%.3f",
                                        "High-frequency micro flutter applied to cloth edges and fine particles.");
                    }

                    // Turbulence Section
                    if (uictx.collapsing_section("Turbulence", renderer::UiIcon::Physics, sec_wind_turbulence_, theme.warning)) {
                        wind_row_slider(9815u, "TurbulenceMultiplier",      wind_env.turbulence_mult, 0.0f, 25.0f, "%.1f",
                                        "Spatial curl turbulence strength creating swirling cross-wind eddies.");
                        wind_row_slider(9816u, "TurbulenceScale",           wind_env.turbulence_scale, 0.1f, 3.0f, "%.2f",
                                        "Spatial frequency of turbulence pockets across the 3D world.");
                    }

                    // Coupled Systems & Visualizers
                    if (uictx.collapsing_section("Coupled Simulation & Debug", renderer::UiIcon::Grid, sec_wind_coupling_, theme.positive)) {
                        const f32 bw2 = (uictx.w - 6.0f * sc) * 0.5f;
                        if (uictx.button_at(uictx.x, uictx.y, bw2, 22.0f * sc,
                                            wind_env.drive_cloth ? "Cloth: ON" : "Cloth: OFF",
                                            wind_env.drive_cloth, theme.positive, 10.5f)) {
                            wind_env.drive_cloth = !wind_env.drive_cloth;
                        }
                        if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 22.0f * sc,
                                            wind_env.drive_water ? "Water: ON" : "Water: OFF",
                                            wind_env.drive_water, theme.accent, 10.5f)) {
                            wind_env.drive_water = !wind_env.drive_water;
                        }
                        uictx.y += 26.0f * sc;
                        if (uictx.button_at(uictx.x, uictx.y, bw2, 22.0f * sc,
                                            wind_env.show_wind_field ? "3D Vectors ON" : "3D Vectors",
                                            wind_env.show_wind_field, theme.warning, 10.5f)) {
                            wind_env.show_wind_field = !wind_env.show_wind_field;
                        }
                        if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 22.0f * sc,
                                            wind_env.show_wind_graph ? "Graph ON" : "Wind Graph",
                                            wind_env.show_wind_graph, theme.danger, 10.5f)) {
                            wind_env.show_wind_graph = !wind_env.show_wind_graph;
                        }
                        uictx.y += 28.0f * sc;
                    }

                    uictx.end_floating_window(win_wind_env_);

                    // Pinned FrostEd Context Help Footer outside the scroll region (stays locked to bottom while resizing!)
                    const f32 ww = win_wind_env_.w * sc;
                    const f32 hh = win_wind_env_.h * sc;
                    const f32 foot_h = 46.0f * sc;
                    const f32 foot_y = win_wind_env_.y + hh - foot_h - 2.0f * sc;
                    ui.push_clip(win_wind_env_.x + 2.0f * sc, foot_y, ww - 18.0f * sc, foot_h);
                    ui.rect(win_wind_env_.x + 2.0f * sc, foot_y, ww - 4.0f * sc, foot_h, theme.well);
                    ui.rect(win_wind_env_.x + 2.0f * sc, foot_y, ww - 4.0f * sc, 1.0f * sc, theme.border);
                    ui.text(win_wind_env_.x + 10.0f * sc, foot_y + 5.0f * sc, wind_help_title_, 10.8f * sc, theme.text);
                    ui.text(win_wind_env_.x + 10.0f * sc, foot_y + 21.0f * sc,
                            renderer::ui_fit_label(ui, wind_help_desc_, 10.0f * sc, std::max(40.0f * sc, ww - 30.0f * sc)),
                            10.0f * sc, theme.muted_text);
                    ui.pop_clip();
                }
            } else if (wid == 1 && win_view_forces_.open) {
                if (uictx.begin_floating_window(win_view_forces_, "View / Forces", renderer::UiIcon::Physics,
                                                theme.warning, floating_z_counter_, win_view_forces_.z_order == max_z,
                                                lmb_dbl, 0.0f)) {
                    auto chk_row = [&](std::string_view lbl, bool& flag, const Vec4& col) {
                        const f32 rh = 24.0f * sc;
                        const bool hov = !uictx.blocked && (uictx.mx >= uictx.x && uictx.mx <= uictx.x + uictx.w &&
                                                            uictx.my >= uictx.y && uictx.my <= uictx.y + rh);
                        if (hov) ui.rect_rounded(uictx.x, uictx.y, uictx.w, rh, 5.0f * sc, theme.card_hover);
                        const f32 bx = uictx.x + 4.0f * sc;
                        const f32 by = uictx.y + (rh - 14.0f * sc) * 0.5f;
                        ui.rect_rounded(bx, by, 14.0f * sc, 14.0f * sc, 3.0f * sc,
                                        flag ? renderer::ui_tint(theme.well, col, 0.35f) : theme.well,
                                        flag ? col : theme.border_strong, 1.0f * sc);
                        if (flag) {
                            ui.line(bx + 3.0f * sc, by + 7.0f * sc, bx + 6.0f * sc, by + 10.5f * sc, 1.6f * sc, col);
                            ui.line(bx + 6.0f * sc, by + 10.5f * sc, bx + 11.0f * sc, by + 3.5f * sc, 1.6f * sc, col);
                        }
                        ui.text(bx + 20.0f * sc, uictx.text_y(uictx.y, rh, 11.5f * sc), lbl, 11.5f * sc,
                                flag ? theme.text : theme.muted_text);
                        if (hov && uictx.lmb_press) flag = !flag;
                        uictx.y += rh + 1.0f * sc;
                    };

                    chk_row("Force bounds",          wind_env.show_force_bounds, theme.accent);
                    chk_row("Wind graph",            wind_env.show_wind_graph,   theme.warning);
                    chk_row("3D Wind vector field",  wind_env.show_wind_field,   theme.danger);
                    uictx.separator();
                    chk_row("Collision wireframes",  show_collider_debug,        theme.positive);
                    chk_row("Light ranges",          show_light_debug,           theme.warning);
                    chk_row("3D Audio HRTF zones",   show_audio_debug,           Vec4{0.20f, 0.92f, 0.78f, 1.0f});
                    chk_row("Camera frustums",       show_camera_debug,          theme.domain_camera);

                    uictx.end_floating_window(win_view_forces_);
                }
            } else if (wid == 2 && win_mat_graph_.open) {
                draw_material_graph_window(uictx, ui, world, input, sc, win_mat_graph_.z_order == max_z, lmb_dbl);
            } else if (wid == 3 && win_rig_studio_.open) {
                draw_rig_studio_window(uictx, ui, world, input, sc, win_rig_studio_.z_order == max_z, lmb_dbl);
            } else if (wid == 4 && win_pawn_studio_.open) {
                draw_pawn_studio_window(uictx, ui, world, input, sc, win_pawn_studio_.z_order == max_z, lmb_dbl);
            } else if (wid == 5 && win_hdri_studio_.open) {
                draw_hdri_studio_window(uictx, ui, world, input, sc, win_hdri_studio_.z_order == max_z, lmb_dbl);
            } else if (wid == 6 && win_fracture_studio_.open) {
                draw_fracture_studio_window(uictx, ui, world, input, sc, win_fracture_studio_.z_order == max_z, lmb_dbl);
            } else if (wid == 7 && win_grid_box_studio_.open) {
                draw_grid_box_studio_window(uictx, ui, world, input, cam, sc, win_grid_box_studio_.z_order == max_z, lmb_dbl);
            } else if (wid == 8 && win_retopo_.open) {
                draw_retopo_window(uictx, ui, world, sc, win_retopo_.z_order == max_z, lmb_dbl);
            } else if (wid == 9 && win_actor_studio_.open) {
                draw_actor_studio_window(uictx, ui, world, input, cam, sc, win_actor_studio_.z_order == max_z, lmb_dbl);
            } else if (wid == 10 && win_navmesh_.open) {
                if (uictx.begin_floating_window(win_navmesh_, "AI NavMesh Settings", renderer::UiIcon::Grid,
                                                theme.positive, floating_z_counter_, win_navmesh_.z_order == max_z,
                                                lmb_dbl, 0.0f)) {
                    const auto& st = navmesh_.stats();
                    const std::string summary = navmesh_.valid()
                        ? std::format("Baked: {} nodes | {} floors | {:.1f} ms", st.node_count, st.max_floor_layers, st.bake_ms)
                        : std::string("Not baked yet — click Bake AI NavMesh");
                    ui.rect_rounded(uictx.x, uictx.y, uictx.w, 24.0f * sc, 4.0f * sc, theme.card, theme.border, 1.0f * sc);
                    ui.text(uictx.x + 8.0f * sc, uictx.text_y(uictx.y, 24.0f * sc, 10.2f * sc),
                            renderer::ui_fit_label(ui, summary, 10.2f * sc, uictx.w - 16.0f * sc),
                            10.2f * sc, navmesh_.valid() ? theme.positive : theme.muted_text);
                    uictx.y += 30.0f * sc;

                    auto& ncfg = navmesh_config();
                    wind_row_slider(7601u, "Cell Size (m)",     ncfg.cell_size,     0.20f, 1.50f, "%.2f", "Horizontal voxel resolution (smaller = tighter doorways).");
                    wind_row_slider(7602u, "Cell Height (m)",   ncfg.cell_height,   0.08f, 0.40f, "%.2f", "Vertical voxel step resolution.");
                    wind_row_slider(7603u, "Agent Radius (m)",  ncfg.agent_radius,  0.15f, 1.20f, "%.2f", "Clearance kept away from walls and obstacles.");
                    wind_row_slider(7604u, "Agent Height (m)",  ncfg.agent_height,  0.80f, 3.00f, "%.2f", "Minimum ceiling clearance for multi-floor rooms.");
                    wind_row_slider(7605u, "Max Climb (m)",     ncfg.max_climb,     0.15f, 1.20f, "%.2f", "Maximum stair step height AI can climb.");
                    wind_row_slider(7606u, "Max Slope (deg)",   ncfg.max_slope_deg, 15.0f, 65.0f, "%.0f", "Steepest walkable ramp angle in degrees.");

                    uictx.y += 6.0f * sc;
                    if (uictx.button_at(uictx.x, uictx.y, uictx.w, 26.0f * sc, "Bake AI NavMesh Now", true, theme.positive, 11.0f)) {
                        (void)bake_scene_navmesh(world, false);
                    }
                    uictx.y += 32.0f * sc;
                    const f32 bw2 = (uictx.w - 6.0f * sc) * 0.5f;
                    if (uictx.button_at(uictx.x, uictx.y, bw2, 23.0f * sc,
                                        show_navmesh_overlay_ ? "Overlay: ON" : "Overlay: OFF",
                                        show_navmesh_overlay_, theme.accent, 10.2f)) {
                        show_navmesh_overlay_ = !show_navmesh_overlay_;
                        if (show_navmesh_overlay_ && !navmesh_.valid()) (void)bake_scene_navmesh(world, false);
                    }
                    if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 23.0f * sc,
                                        "Reset Defaults", false, theme.warning, 10.2f)) {
                        reset_navmesh_config();
                        toast("AI NavMesh settings reset to defaults");
                    }
                    uictx.y += 28.0f * sc;
                    uictx.end_floating_window(win_navmesh_);
                }
            } else if (wid == 11 && win_export_game_.open) {
                if (uictx.begin_floating_window(win_export_game_, "Export Standalone Game (Windows x64)",
                                                renderer::UiIcon::Build, theme.positive, floating_z_counter_,
                                                win_export_game_.z_order == max_z, lmb_dbl, 46.0f)) {
                    auto& ec = export_ui_.cfg;
                    const f32 half_w = (uictx.w - 8.0f * sc) * 0.5f;

                    ui.text(uictx.x, uictx.y, "Game Title", 10.0f * sc, theme.muted_text);
                    ui.text(uictx.x + half_w + 8.0f * sc, uictx.y, "Executable Name (.exe)", 10.0f * sc, theme.muted_text);
                    uictx.y += 14.0f * sc;
                    const std::string prev_title = ec.title;
                    (void)uictx.text_input_box(9630u, uictx.x, uictx.y, half_w, 24.0f * sc,
                                               ec.title, "My NOVA Game", input, focused_text_id, true, nullptr, ui_time_sec_);
                    if (ec.title != prev_title && !ec.title.empty()) {
                        ec.exe_name = guerrilla::sanitize_game_filename(ec.title) + ".exe";
                    }
                    (void)uictx.text_input_box(9631u, uictx.x + half_w + 8.0f * sc, uictx.y, half_w, 24.0f * sc,
                                               ec.exe_name, "My_Game.exe", input, focused_text_id, true, nullptr, ui_time_sec_);
                    uictx.y += 30.0f * sc;

                    ui.text(uictx.x, uictx.y, "Export Parent Folder", 10.0f * sc, theme.muted_text);
                    uictx.y += 14.0f * sc;
                    const f32 browse_w = 78.0f * sc;
                    (void)uictx.text_input_box(9632u, uictx.x, uictx.y, uictx.w - browse_w - 6.0f * sc, 24.0f * sc,
                                               export_ui_.output_parent_dir, "Select output folder...", input, focused_text_id,
                                               true, nullptr, ui_time_sec_);
                    if (uictx.button_at(uictx.x + uictx.w - browse_w, uictx.y, browse_w, 24.0f * sc,
                                        "Browse...", false, theme.accent, 10.2f)) {
                        const auto picked = pick_folder_dialog(L"NOVA PRISM — Select Game Export Folder");
                        if (!picked.empty()) export_ui_.output_parent_dir = picked.string();
                    }
                    uictx.y += 30.0f * sc;

                    ui.text(uictx.x, uictx.y, "Start Scene (inside exported assets/)", 10.0f * sc, theme.muted_text);
                    uictx.y += 14.0f * sc;
                    (void)uictx.text_input_box(9633u, uictx.x, uictx.y, uictx.w, 24.0f * sc,
                                               ec.start_scene, "Scenes/MainLevel.nscene", input, focused_text_id,
                                               true, nullptr, ui_time_sec_);
                    uictx.y += 30.0f * sc;

                    // Resolution presets
                    ui.text(uictx.x, uictx.y, std::format("Launch Resolution ({}x{})", ec.width, ec.height), 10.0f * sc, theme.muted_text);
                    uictx.y += 15.0f * sc;
                    const f32 rw3 = (uictx.w - 12.0f * sc) / 3.0f;
                    if (uictx.button_at(uictx.x, uictx.y, rw3, 22.0f * sc, "720p (1280x720)",
                                        ec.width == 1280u, theme.accent, 9.8f)) { ec.width = 1280u; ec.height = 720u; }
                    if (uictx.button_at(uictx.x + rw3 + 6.0f * sc, uictx.y, rw3, 22.0f * sc, "1080p (1920x1080)",
                                        ec.width == 1920u, theme.accent, 9.8f)) { ec.width = 1920u; ec.height = 1080u; }
                    if (uictx.button_at(uictx.x + (rw3 + 6.0f * sc) * 2.0f, uictx.y, rw3, 22.0f * sc, "1440p (2560x1440)",
                                        ec.width == 2560u, theme.accent, 9.8f)) { ec.width = 2560u; ec.height = 1440u; }
                    uictx.y += 28.0f * sc;

                    // Launch & packaging toggles (2x2)
                    if (uictx.button_at(uictx.x, uictx.y, half_w, 23.0f * sc,
                                        ec.fullscreen ? "Fullscreen: ON" : "Fullscreen: Windowed",
                                        ec.fullscreen, theme.accent, 10.0f)) { ec.fullscreen = !ec.fullscreen; }
                    if (uictx.button_at(uictx.x + half_w + 8.0f * sc, uictx.y, half_w, 23.0f * sc,
                                        ec.vsync ? "VSync: ON" : "VSync: OFF",
                                        ec.vsync, theme.accent, 10.0f)) { ec.vsync = !ec.vsync; }
                    uictx.y += 27.0f * sc;
                    if (uictx.button_at(uictx.x, uictx.y, half_w, 23.0f * sc,
                                        ec.include_dlss ? "Bundle DLSS DLLs: ON" : "Bundle DLSS DLLs: OFF",
                                        ec.include_dlss, theme.positive, 10.0f)) { ec.include_dlss = !ec.include_dlss; }
                    if (uictx.button_at(uictx.x + half_w + 8.0f * sc, uictx.y, half_w, 23.0f * sc,
                                        ec.include_legacy_launcher ? "Legacy GPU .bat: ON" : "Legacy GPU .bat: OFF",
                                        ec.include_legacy_launcher, theme.warning, 10.0f)) {
                        ec.include_legacy_launcher = !ec.include_legacy_launcher;
                    }
                    uictx.y += 27.0f * sc;
                    if (uictx.button_at(uictx.x, uictx.y, uictx.w, 23.0f * sc,
                                        ec.smart_trim_assets ? "Smart Asset Trim (Skip Unused Models): ON" : "Smart Asset Trim: OFF (Copy All)",
                                        ec.smart_trim_assets, theme.positive, 10.0f)) {
                        ec.smart_trim_assets = !ec.smart_trim_assets;
                    }
                    uictx.y += 27.0f * sc;
                    if (uictx.button_at(uictx.x, uictx.y, half_w, 23.0f * sc,
                                        ec.pack_npak ? "Pack assets.npak (Zstd): ON" : "Pack assets.npak: OFF",
                                        ec.pack_npak, theme.accent, 9.8f)) {
                        ec.pack_npak = !ec.pack_npak;
                    }
                    if (uictx.button_at(uictx.x + half_w + 8.0f * sc, uictx.y, half_w, 23.0f * sc,
                                        ec.bundle_ntex_cache ? "GPU .ntex BC7/BC5: ON" : "GPU .ntex Cache: OFF",
                                        ec.bundle_ntex_cache, theme.positive, 9.8f)) {
                        ec.bundle_ntex_cache = !ec.bundle_ntex_cache;
                    }
                    uictx.y += 30.0f * sc;


                    // Result status card + Open Export Folder button
                    if (export_ui_.last_result.ok) {
                        const f64 mb = static_cast<f64>(export_ui_.last_result.total_bytes) / (1024.0 * 1024.0);
                        const bool has_pak = export_ui_.last_result.pak_packed_bytes > 0;
                        const std::string ready_s = has_pak
                            ? std::format("READY: {} files ({:.1f} MB) | .npak {:.1f} -> {:.1f} MB",
                                          export_ui_.last_result.files_copied, mb,
                                          static_cast<f64>(export_ui_.last_result.pak_raw_bytes) / (1024.0 * 1024.0),
                                          static_cast<f64>(export_ui_.last_result.pak_packed_bytes) / (1024.0 * 1024.0))
                            : std::format("READY: {} files ({:.1f} MB)", export_ui_.last_result.files_copied, mb);
                        ui.rect_rounded(uictx.x, uictx.y, uictx.w, 46.0f * sc, 5.0f * sc,
                                        renderer::ui_tint(theme.card, theme.positive, 0.14f), theme.positive, 1.0f * sc);
                        ui.text(uictx.x + 8.0f * sc, uictx.y + 6.0f * sc,
                                renderer::ui_fit_label(ui, ready_s, 10.2f * sc, uictx.w - 16.0f * sc),
                                10.2f * sc, theme.positive);
                        ui.text(uictx.x + 8.0f * sc, uictx.y + 23.0f * sc,
                                renderer::ui_fit_label(ui, export_ui_.last_result.output_dir.string(), 9.4f * sc, uictx.w - 16.0f * sc),
                                9.4f * sc, theme.text);
                        uictx.y += 52.0f * sc;
                        {
                            // Asset cook summary: missing references are the files the game will fail to load.
                            const auto& lr = export_ui_.last_result;
                            const bool miss = lr.missing_refs > 0;
                            const std::string cook_s =
                                miss ? std::format("Cook: {} referenced files | {} MISSING - see cook_report.txt",
                                                   lr.cooked_files, lr.missing_refs)
                                     : std::format("Cook: {} referenced files | 0 missing | {} paths portable | {} GPU textures",
                                                   lr.cooked_files, lr.rewritten_files, lr.ntex_files);
                            ui.text(uictx.x + 2.0f * sc, uictx.y,
                                    renderer::ui_fit_label(ui, cook_s, 9.8f * sc, uictx.w - 4.0f * sc), 9.8f * sc,
                                    miss ? theme.warning : theme.muted_text);
                            uictx.y += 18.0f * sc;
                        }
                        if (export_ui_.last_result.runtime_is_editor_binary) {
                            // nova_game.exe (shipping runtime) was not built: the full Studio exe went into the game.
                            ui.rect_rounded(uictx.x, uictx.y, uictx.w, 26.0f * sc, 5.0f * sc,
                                            renderer::ui_tint(theme.card, theme.danger, 0.18f), theme.danger, 1.0f * sc);
                            ui.text(uictx.x + 8.0f * sc, uictx.y + 7.0f * sc,
                                    renderer::ui_fit_label(ui, "Studio exe shipped: build target nova_game, then export again",
                                                           9.6f * sc, uictx.w - 16.0f * sc),
                                    9.6f * sc, theme.danger);
                            uictx.y += 32.0f * sc;
                        }
                        if (uictx.button_at(uictx.x, uictx.y, uictx.w, 24.0f * sc,
                                            "Open Exported Game Folder in Explorer", false, theme.accent, 10.4f)) {
                            open_folder_in_explorer(export_ui_.last_result.output_dir);
                        }
                        uictx.y += 28.0f * sc;
                    } else if (!export_ui_.last_result.error.empty()) {
                        ui.rect_rounded(uictx.x, uictx.y, uictx.w, 30.0f * sc, 5.0f * sc,
                                        renderer::ui_tint(theme.card, theme.danger, 0.18f), theme.danger, 1.0f * sc);
                        ui.text(uictx.x + 8.0f * sc, uictx.y + 8.0f * sc,
                                renderer::ui_fit_label(ui, export_ui_.last_result.error, 9.6f * sc, uictx.w - 16.0f * sc),
                                9.6f * sc, theme.danger);
                        uictx.y += 36.0f * sc;
                    }
                    const f32 ex_body_x = uictx.x;
                    const f32 ex_body_w = uictx.w;
                    uictx.end_floating_window(win_export_game_);

                    // Primary Export button pinned in the footer, outside the scroll region: it stays visible
                    // however small the window or its dock tab is.
                    {
                        const f32 ww = win_export_game_.w * sc;
                        const f32 hh = win_export_game_.h * sc;
                        const f32 foot_h = 46.0f * sc;
                        const f32 foot_y = win_export_game_.y + hh - foot_h - 2.0f * sc;
                        ui.rect(win_export_game_.x + 2.0f * sc, foot_y, ww - 4.0f * sc, foot_h, theme.well);
                        ui.rect(win_export_game_.x + 2.0f * sc, foot_y, ww - 4.0f * sc, 1.0f * sc, theme.border);
                        if (uictx.button_at(ex_body_x, foot_y + 8.0f * sc, ex_body_w, 30.0f * sc,
                                            "BUILD & EXPORT STANDALONE GAME", true, theme.positive, 11.4f)) {
                            const std::filesystem::path out_dir = export_ui_.output_parent_dir.empty()
                                                                      ? std::filesystem::path("ExportedGames")
                                                                      : std::filesystem::path(export_ui_.output_parent_dir);
                            (void)export_standalone_game(export_ui_.cfg, out_dir);
                        }
                    }
                }
            } else if (wid == 12 && win_game_ui_studio_.open) {
                draw_game_ui_studio_window(uictx, ui, input, sc, win_game_ui_studio_.z_order == max_z, lmb_dbl);
            } else if (wid == 13 && win_explosion_studio_.open) {
                draw_explosion_studio_window(uictx, ui, input, sc, win_explosion_studio_.z_order == max_z, lmb_dbl, world, cam);
            } else if (wid == 14 && win_level_wiring_.open) {
                draw_level_wiring_window(uictx, ui, world, input, cam, sc, win_level_wiring_.z_order == max_z, lmb_dbl);
            } else if (wid == 15 && win_profiler_debugger_.open) {
                draw_profiler_debugger_window(uictx, ui, input, sc, win_profiler_debugger_.z_order == max_z, lmb_dbl);
            } else if (wid == 16 && win_particle_fx_studio_.open) {
                draw_particle_fx_studio_window(uictx, ui, input, cam, sc, win_particle_fx_studio_.z_order == max_z, lmb_dbl);
            } else if (wid == 17 && win_cutscene_sequencer_.open) {
                draw_cutscene_sequencer_window(uictx, ui, world, input, cam, sc, win_cutscene_sequencer_.z_order == max_z, lmb_dbl);
            } else if (wid == 18 && win_localization_studio_.open) {
                draw_localization_studio_window(uictx, ui, input, sc, win_localization_studio_.z_order == max_z, lmb_dbl);
            } else if (wid == 19 && win_world_streaming_.open) {
                draw_world_streaming_window(uictx, ui, cam, sc, win_world_streaming_.z_order == max_z, lmb_dbl);
            }
        }
        uictx.blocked = base_blocked;
    }
