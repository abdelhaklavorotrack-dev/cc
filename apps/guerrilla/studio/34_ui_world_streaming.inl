    // =========================================================================
    // NOVA STUDIO 1.0 — PHASE J: WORLD PARTITION STREAMING, OCCLUSION & BUDGET
    // Window ID 19 (Dockable Chrome Tab / Split View / Isolate / Floating)
    //   - Live 2D Top-Down World Partition Cell Map (Loaded vs Unloaded cells)
    //   - Conservative 64x36 CPU Software Occlusion + Sub-Pixel Screen Culling
    //   - Dynamic Frame-Budget Auto-LOD Controller (60 / 90 / 120 FPS)
    //   - Crash Reporter & On-Demand Diagnostic Snapshot Export
    // =========================================================================

    nova::world::WorldStreamingSystem world_streaming_{};
    std::vector<nova::world::StreamingItemProxy> streaming_proxies_{};
    std::vector<u8> streaming_vis_mask_{};
    std::vector<u8> streaming_resident_mask_{}; // 1 = keep GPU data (render item 7), see WorldStreamingSystem::evaluate

    void open_world_streaming_studio(bool dock_split = true) {
        win_world_streaming_.open = true;
        win_world_streaming_.minimized = false;
        win_world_streaming_.z_order = ++floating_z_counter_;
        if (dock_split) {
            dock_window_as_tab(19, true);
        }
    }

    // Not drawn this frame but its meshes / texture mips must stay resident (occluded, sub-pixel, or in a cell about
    // to load). False only for entities whose world cell is unloaded and beyond the prefetch ring.
    [[nodiscard]] bool is_entity_stream_resident(usize ei) const noexcept {
        return ei >= streaming_resident_mask_.size() || streaming_resident_mask_[ei] != 0u;
    }

    [[nodiscard]] bool is_entity_streamed_visible(usize ei) const noexcept {
        if (!world_streaming_.config.enabled &&
            !world_streaming_.config.occlusion_culling &&
            !world_streaming_.config.screen_size_culling) {
            return true;
        }
        return (ei < streaming_vis_mask_.size()) ? (streaming_vis_mask_[ei] != 0u) : true;
    }

    void evaluate_world_streaming(const renderer::Camera& cam, f32 vp_w, f32 vp_h, f64 gpu_ms_val, f32 dt) {
        world_streaming_.set_assets_root(asset_vfs_.root());
        const auto& cfg = world_streaming_.config;
        if (cfg.auto_lod_budget) {
            render_controls.lod_pixel_error = world_streaming_.step_auto_lod(render_controls.lod_pixel_error, gpu_ms_val, dt);
        }
        const bool need_eval = cfg.enabled || cfg.occlusion_culling || cfg.screen_size_culling || win_world_streaming_.open;
        if (!need_eval) {
            streaming_vis_mask_.clear();
            streaming_resident_mask_.clear();
            return;
        }

        streaming_proxies_.clear();
        streaming_proxies_.reserve(entities.size());
        for (usize i = 0; i < entities.size(); ++i) {
            const auto& e = entities[i];
            nova::world::StreamingItemProxy p{};
            p.entity_index = static_cast<u32>(i);
            p.center = e.world_center();
            const Vec3 he{
                std::max(0.05f, std::abs(e.half_extents.x * e.scale.x)),
                std::max(0.05f, std::abs(e.half_extents.y * e.scale.y)),
                std::max(0.05f, std::abs(e.half_extents.z * e.scale.z)),
            };
            p.half_extents = he;
            p.radius = math::length(he);
            p.always_loaded = !e.visible ||
                              (static_cast<int>(i) == selected) ||
                              e.is_static_village ||
                              e.kind == EntityKind::Terrain ||
                              e.kind == EntityKind::Water ||
                              e.kind == EntityKind::Plane ||
                              e.kind == EntityKind::PointLight ||
                              e.kind == EntityKind::CineCamera ||
                              e.kind == EntityKind::PlayerPawn ||
                              e.kind == EntityKind::RigidEmitter;
            p.can_occlude = e.visible && !e.is_static_village &&
                            (e.kind == EntityKind::Mesh || e.kind == EntityKind::GridBox || e.kind == EntityKind::DestructibleWall) &&
                            (he.x >= 0.6f && he.y >= 0.8f && he.z >= 0.6f);
            p.asset_rel_path = e.source_path;
            streaming_proxies_.push_back(std::move(p));
        }

        const f32 aspect = std::max(0.1f, vp_w / std::max(1.0f, vp_h));
        const Mat4 view = math::look_at(cam.position, cam.target, cam.up);
        const Mat4 proj = math::perspective(cam.fov_y, aspect, std::max(0.05f, cam.z_near), std::max(20.0f, cam.z_far));
        const Mat4 vp = proj * view;

        world_streaming_.evaluate(cam.position, vp, vp_w, vp_h, cam.fov_y, streaming_proxies_, streaming_vis_mask_,
                                  &streaming_resident_mask_);
    }

    void draw_world_streaming_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui,
                                     const renderer::Camera& cam, f32 sc, bool focused, bool lmb_dbl) {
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
        const Vec4 col_cyan = Vec4{0.20f, 0.88f, 0.96f, 1.0f};

        if (!uictx.begin_floating_window(win_world_streaming_, "NOVA World Partition & Performance Budget",
                                         renderer::UiIcon::Grid, col_green, floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }

        auto& cfg = world_streaming_.config;
        const auto& st = world_streaming_.stats();
        const f32 cx = uictx.x;
        const f32 cw = uictx.w;

        // ---- 1. Live KPI Strip (4 cards) ----
        {
            const f32 kh = 42.0f * sc;
            const f32 kw = (cw - 12.0f * sc) * 0.25f;
            auto kpi = [&](int idx, const char* lbl, const std::string& val, const Vec4& acc) {
                const f32 kx = cx + static_cast<f32>(idx) * (kw + 4.0f * sc);
                ui.rect_rounded(kx, uictx.y, kw, kh, 6.0f * sc, col_card, col_border, 1.0f * sc);
                ui.rect(kx + 6.0f * sc, uictx.y + 1.0f * sc, kw - 12.0f * sc, 2.0f * sc, acc);
                ui.text(kx + 7.0f * sc, uictx.y + 5.0f * sc, lbl, 9.2f * sc, col_muted);
                ui.text(kx + 7.0f * sc, uictx.y + 20.0f * sc, renderer::ui_fit_label(ui, val, 12.2f * sc, kw - 12.0f * sc),
                        12.2f * sc, col_text);
            };
            kpi(0, "CELLS LOADED", std::format("{} / {}", st.loaded_cells, st.total_cells), col_green);
            kpi(1, "STREAMED OUT", std::format("{}", st.streamed_out), st.streamed_out > 0 ? col_amber : col_muted);
            kpi(2, "OCCLUDED", std::format("{} ({} occ)", st.occluded_culled, st.occluders_rasterized), col_cyan);
            kpi(3, "SUB-PX / MS", std::format("{} | {:.2f}ms", st.screen_size_culled, st.eval_ms), col_accent);
            uictx.y += kh + 8.0f * sc;
        }

        // ---- 2. Live 2D Top-Down World Partition Cell Map ----
        {
            const f32 mh = 152.0f * sc;
            const f32 mx0 = cx;
            const f32 my0 = uictx.y;
            ui.rect_rounded(mx0, my0, cw, mh, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(mx0 + 2.0f * sc, my0 + 2.0f * sc, cw - 4.0f * sc, mh - 4.0f * sc);

            const f32 map_span = std::max(cfg.load_radius_m * 2.8f, 160.0f);
            const f32 m_scale = std::min(cw, mh) / map_span;
            const f32 mcx = mx0 + cw * 0.5f;
            const f32 mcy = my0 + mh * 0.5f;
            auto to_map = [&](f32 wx, f32 wz) -> Vec2 {
                return {mcx + (wx - cam.position.x) * m_scale, mcy + (wz - cam.position.z) * m_scale};
            };

            const f32 cs = std::max(8.0f, cfg.cell_size_m);
            const f32 cell_px = std::max(4.0f * sc, cs * m_scale);
            for (const auto& cell : world_streaming_.cells()) {
                const Vec2 tl = to_map(static_cast<f32>(cell.coord.x) * cs, static_cast<f32>(cell.coord.z) * cs);
                const Vec4 fill = cell.loaded ? renderer::ui_alpha(col_green, 0.24f) : renderer::ui_alpha(col_muted, 0.12f);
                const Vec4 bdr = cell.loaded ? renderer::ui_alpha(col_green, 0.72f) : renderer::ui_alpha(col_border, 0.75f);
                ui.rect_rounded(tl.x, tl.y, cell_px - 1.0f, cell_px - 1.0f, 2.0f * sc, fill, bdr, 1.0f * sc);
            }

            // Load radius & unload hysteresis circles
            ui.circle_outline(mcx, mcy, cfg.load_radius_m * m_scale, 1.2f * sc, renderer::ui_alpha(col_green, 0.70f), 32);
            ui.circle_outline(mcx, mcy, (cfg.load_radius_m + cfg.unload_margin_m) * m_scale, 1.0f * sc,
                              renderer::ui_alpha(col_amber, 0.45f), 32);

            // Entity dots
            for (usize i = 0; i < entities.size(); ++i) {
                const auto& e = entities[i];
                if (!e.visible) continue;
                const Vec2 ep = to_map(e.position.x, e.position.z);
                const bool vis = is_entity_streamed_visible(i);
                ui.circle_filled(ep.x, ep.y, (vis ? 2.1f : 1.5f) * sc, vis ? col_cyan : renderer::ui_alpha(col_danger, 0.55f), 6);
            }

            // Camera position & forward indicator
            const Vec3 cf = math::normalize(cam.target - cam.position);
            ui.line(mcx, mcy, mcx + cf.x * 18.0f * sc, mcy + cf.z * 18.0f * sc, 2.0f * sc, col_amber);
            ui.circle_filled(mcx, mcy, 4.0f * sc, col_amber, 10);

            ui.text(mx0 + 8.0f * sc, my0 + 5.0f * sc, "WORLD PARTITION MINIMAP (Top-Down XZ)", 9.2f * sc, col_muted);
            ui.pop_clip();
            uictx.y += mh + 8.0f * sc;
        }

        // ---- 3. World Partition Streaming Controls ----
        (void)uictx.toggle_row("Enable World Partition Streaming", cfg.enabled, col_green);
        (void)uictx.property_slider(9850u, "Cell Size",       cfg.cell_size_m,            16.0f, 256.0f, col_green, "%.0f m");
        (void)uictx.property_slider(9851u, "Load Radius",     cfg.load_radius_m,          30.0f, 500.0f, col_green, "%.0f m");
        (void)uictx.property_slider(9852u, "Unload Margin",   cfg.unload_margin_m,         8.0f, 120.0f, col_amber, "%.0f m");
        (void)uictx.property_slider(9853u, "Landmark Exempt", cfg.always_loaded_radius_m,  4.0f, 100.0f, col_muted, "%.0f m");

        // Async Background Disk / .npak Prefetch & LRU Budget
        (void)uictx.toggle_row("Async Disk / .npak Prefetch", cfg.async_disk_prefetch, col_cyan);
        if (cfg.async_disk_prefetch) {
            (void)uictx.property_slider(9857u, "Prefetch Margin", cfg.prefetch_margin_m, 12.0f, 160.0f, col_cyan, "%.0f m");
            f32 bud = static_cast<f32>(cfg.io_budget_mb);
            if (uictx.property_slider(9858u, "I/O Cache Budget", bud, 64.0f, 2048.0f, col_cyan, "%.0f MB")) {
                cfg.io_budget_mb = static_cast<u32>(std::round(bud));
                world_streaming_.evict_io_cache_to_budget();
            }
            const std::string io_s = std::format("Prefetched {} ({:.1f} MB) | Q {} | Evict {} | Pak {} / Disk {}",
                                                 st.prefetched_assets, st.io_cache_mb, st.io_queue_depth,
                                                 st.evicted_assets, st.pak_hits, st.disk_hits);
            ui.text(cx + 4.0f * sc, uictx.y, renderer::ui_fit_label(ui, io_s, 9.4f * sc, cw - 8.0f * sc), 9.4f * sc, col_muted);
            uictx.y += 16.0f * sc;
        }

        // Asset Cooker & .npak Quick Pack / Mount Strip
        {
            const f32 bw2 = (cw - 6.0f * sc) * 0.5f;
            if (uictx.button_at(cx, uictx.y, bw2, 23.0f * sc, "Cook & Pack assets.npak", false, col_green, 9.6f,
                                "Pack current assets directory into compressed Zstd assets.npak")) {
                const auto pak_out = asset_vfs_.root().parent_path() / "assets.npak";
                const auto pst = nova::pak::pack_directory(asset_vfs_.root(), pak_out, 3);
                if (pst.ok) {
                    (void)nova::pak::global_pak().mount(pak_out);
                    toast(std::format("Packed assets.npak: {} files ({:.1f} -> {:.1f} MB in {:.0f} ms)",
                                      pst.files_packed,
                                      static_cast<f64>(pst.raw_bytes) / (1024.0 * 1024.0),
                                      static_cast<f64>(pst.packed_bytes) / (1024.0 * 1024.0),
                                      pst.elapsed_ms));
                } else {
                    toast("Pack .npak failed: " + pst.error);
                }
            }
            const bool pak_on = nova::pak::global_pak().is_mounted();
            const std::string pak_lbl = pak_on
                ? std::format("NPAK Mounted ({})", nova::pak::global_pak().entry_count())
                : "Mount assets.npak";
            if (uictx.button_at(cx + bw2 + 6.0f * sc, uictx.y, bw2, 23.0f * sc, pak_lbl, pak_on, col_accent, 9.6f)) {
                if (pak_on) {
                    nova::pak::global_pak().unmount();
                    toast("Unmounted assets.npak");
                } else {
                    const auto pak_p = asset_vfs_.root().parent_path() / "assets.npak";
                    std::string err;
                    if (nova::pak::global_pak().mount(pak_p, &err)) {
                        toast(std::format("Mounted assets.npak ({} assets)", nova::pak::global_pak().entry_count()));
                    } else {
                        toast(err);
                    }
                }
            }
            uictx.y += 28.0f * sc;
        }

        uictx.separator();

        // ---- 4. Occlusion & Performance Budget Auto-LOD ----
        (void)uictx.toggle_row("Software Occlusion Culling (64x36 Hi-Z)", cfg.occlusion_culling, col_cyan);
        if (cfg.occlusion_culling) {
            f32 mo = static_cast<f32>(cfg.max_occluders);
            if (uictx.property_slider(9854u, "Max Occluders", mo, 4.0f, 64.0f, col_cyan, "%.0f")) {
                cfg.max_occluders = static_cast<u32>(std::round(mo));
            }
        }
        (void)uictx.toggle_row("Sub-Pixel Screen-Size Culling", cfg.screen_size_culling, col_accent);
        if (cfg.screen_size_culling) {
            (void)uictx.property_slider(9855u, "Min Screen Size", cfg.min_screen_px, 1.0f, 16.0f, col_accent, "%.1f px");
        }
        (void)uictx.toggle_row("Dynamic Auto-LOD Budget", cfg.auto_lod_budget, col_amber);
        if (cfg.auto_lod_budget) {
            (void)uictx.property_slider(9856u, "Target FPS", cfg.target_fps, 30.0f, 144.0f, col_amber, "%.0f fps");
            ui.text(cx + 4.0f * sc, uictx.y,
                    std::format("Live LOD Pixel Error: {:.2f} px", render_controls.lod_pixel_error), 9.6f * sc, col_muted);
            uictx.y += 16.0f * sc;
        }

        uictx.separator();

        // ---- 5. Crash Reporter & Diagnostic Snapshot ----
        ui.text(cx, uictx.y, "CRASH REPORTER & RELEASE DIAGNOSTICS", 9.8f * sc, col_amber);
        uictx.y += 16.0f * sc;
        const f32 bw2 = (cw - 6.0f * sc) * 0.5f;
        if (uictx.button_at(cx, uictx.y, bw2, 24.0f * sc, "Export Diagnostic Report", false, col_accent, 9.8f)) {
            const std::string summary = std::format(
                "Scene Entities: {}\nStreaming Cells: {}/{} loaded | Streamed Out: {} | Occluded: {} | Sub-px: {}\n"
                "CPU: {:.2f} ms | GPU: {:.2f} ms | LOD Error: {:.2f} px | RT: {} | PT: {}\n"
                "Active Locale: {} | Actor Instances: {} | Variables: {}",
                entities.size(), st.loaded_cells, st.total_cells, st.streamed_out, st.occluded_culled, st.screen_size_culled,
                prof_dbg_.cpu_last, prof_dbg_.gpu_last, render_controls.lod_pixel_error,
                render_controls.ray_tracing ? "ON" : "OFF", render_controls.path_tracing ? "ON" : "OFF",
                loc_studio_.table.locale(), actor_runtime_.instance_count(), actor_runtime_.vars().size());
            const auto p = nova::crash::write_diagnostic_snapshot(summary);
            if (!p.empty()) toast("Saved Diagnostic Report -> " + p.filename().string());
            else toast("Failed to write diagnostic report");
        }
        if (uictx.button_at(cx + bw2 + 6.0f * sc, uictx.y, bw2, 24.0f * sc, "Open Crashes Folder", false, col_muted, 9.8f)) {
            std::error_code ec;
            std::filesystem::create_directories(nova::crash::crash_directory(), ec);
            open_folder_in_explorer(nova::crash::crash_directory());
        }
        uictx.y += 30.0f * sc;

        uictx.end_floating_window(win_world_streaming_);
    }
