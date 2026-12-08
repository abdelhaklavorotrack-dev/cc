    // =========================================================================
    // NOVA STUDIO 1.0 — PHASE I.2: DATA-DRIVEN PARTICLE FX STUDIO (.nova.fx.json)
    // Window ID 16 (Dockable Chrome Tab / Split View / Isolate / Floating)
    //   - Create, edit, live-preview, and save custom .nova.fx.json particle assets
    //   - Full volumetric billow/smoke/fire/shockwave + 3D physical chip/spark layers
    //   - Directly playable via Actor Studio VFX Slots, PlayFX(slot/path), & Preview
    // =========================================================================

    struct ParticleFxStudioState {
        gameplay::actor::ParticleFxAsset asset = gameplay::actor::make_vfx_starter(gameplay::actor::VfxStarterTemplate::FireSparks);
        std::filesystem::path file_path{};
        std::string rel_path{};
        bool dirty = false;
        bool auto_preview = false;
        f32 last_preview_time = -10.0f;
        bool sec_billow = true;
        bool sec_chips = true;
        bool sec_playback = false;
        std::unordered_map<std::string, gameplay::actor::ParticleFxAsset> cache{};
    };

    ParticleFxStudioState fx_studio_{};

    void open_particle_fx_studio(bool dock_split = true) {
        win_particle_fx_studio_.open = true;
        win_particle_fx_studio_.minimized = false;
        win_particle_fx_studio_.z_order = ++floating_z_counter_;
        if (dock_split) {
            dock_window_as_tab(16, true);
        }
    }

    void open_particle_fx_file(const std::filesystem::path& abs_path) {
        gameplay::actor::ParticleFxAsset loaded{};
        std::string err;
        if (!gameplay::actor::load_vfx_asset(abs_path, loaded, &err)) {
            toast("Could not load FX: " + err);
            return;
        }
        fx_studio_.asset = std::move(loaded);
        fx_studio_.file_path = abs_path;
        std::error_code ec;
        const auto rel = std::filesystem::relative(abs_path, asset_vfs_.root(), ec);
        fx_studio_.rel_path = (!ec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0)
                                  ? rel.generic_string() : abs_path.generic_string();
        fx_studio_.dirty = false;
        open_particle_fx_studio(dock_split_mode_);
        toast("Opened Particle FX -> " + abs_path.filename().string());
    }

    void emit_vfx_asset(const gameplay::actor::ParticleFxAsset& fx, const Vec3& pos, f32 scale = 1.0f) noexcept {
        const f32 k = std::clamp(scale, 0.1f, 4.0f);
        const f32 sk = std::sqrt(k);

        // 1. Volumetric Billow / Smoke / Fire / Dust Layer
        const auto& b = fx.billow;
        for (u32 i = 0; i < b.count; ++i) {
            const f32 ang = houdini_range(0.0f, 6.283185f);
            const f32 r_off = houdini_range(0.0f, b.spawn_radius) * k;
            const Vec3 p{pos.x + std::cos(ang) * r_off,
                         pos.y + houdini_range(0.0f, std::max(0.08f, b.spawn_radius * 0.5f)) * k,
                         pos.z + std::sin(ang) * r_off};
            const f32 spd = houdini_range(b.speed_min, std::max(b.speed_min, b.speed_max)) * sk;
            const f32 upv = houdini_range(b.upward_min, std::max(b.upward_min, b.upward_max)) * sk;
            const Vec3 vel{std::cos(ang) * spd, upv, std::sin(ang) * spd};
            const f32 life = houdini_range(b.life_min, std::max(b.life_min, b.life_max));
            spawn_houdini_dust(p, vel, b.radius_start * k, b.radius_end * k, life, b.opacity, b.tint, 0.0f);
        }
        if (b.shockwave_ring) {
            const f32 gy = has_terrain_ground() ? ground_height_at(pos.x, pos.z) + 0.15f : pos.y + 0.12f;
            spawn_houdini_dust({pos.x, gy, pos.z}, {0.0f, 0.12f, 0.0f},
                               b.ring_r0 * k, b.ring_r1 * k, b.ring_life, b.ring_opacity, b.tint, 1.0f);
        }

        // 2. 3D Physical Chips / Sparks / Debris Layer
        const auto& c = fx.chips;
        for (u32 i = 0; i < c.count; ++i) {
            const f32 ang = houdini_range(0.0f, 6.283185f);
            const f32 r_off = houdini_range(0.0f, c.spawn_radius) * k;
            const Vec3 p{pos.x + std::cos(ang) * r_off,
                         pos.y + houdini_range(0.02f, std::max(0.10f, c.spawn_radius * 0.6f)) * k,
                         pos.z + std::sin(ang) * r_off};
            const f32 spd = houdini_range(c.speed_min, std::max(c.speed_min, c.speed_max)) * sk;
            const f32 upv = houdini_range(c.upward_min, std::max(c.upward_min, c.upward_max)) * sk;
            const Vec3 vel{std::cos(ang) * spd, upv, std::sin(ang) * spd};
            const f32 sc_chip = houdini_range(c.scale_min, std::max(c.scale_min, c.scale_max)) * k;
            const f32 shade = houdini_range(0.80f, 1.12f);
            spawn_houdini_chip(p, vel, sc_chip, c.tint * shade);
            // Apply custom chip lifetime on the newly spawned chip
            const u32 last_idx = (houdini_chip_cursor_ + kMaxHoudiniChips - 1u) % kMaxHoudiniChips;
            houdini_chips_[last_idx].life = houdini_range(c.life_min, std::max(c.life_min, c.life_max));
        }
    }

    // Resolves either a custom .nova.fx.json asset path OR a built-in VfxPreset name.
    bool emit_vfx_by_name_or_path(std::string_view spec, const Vec3& pos, f32 scale = 1.0f) {
        if (spec.empty()) return false;
        const std::string key(spec);
        // 1. Check if spec matches a cached or on-disk .nova.fx.json file
        if (key.ends_with(".nova.fx.json") || key.find('/') != std::string::npos || key.find('\\') != std::string::npos) {
            auto it = fx_studio_.cache.find(key);
            if (it == fx_studio_.cache.end()) {
                std::filesystem::path p(key);
                std::error_code ec;
                if (!p.is_absolute() || !std::filesystem::exists(p, ec)) {
                    const auto p1 = asset_vfs_.root() / p;
                    const auto p2 = asset_vfs_.root() / "fx" / p.filename();
                    if (std::filesystem::exists(p1, ec)) p = p1;
                    else if (std::filesystem::exists(p2, ec)) p = p2;
                }
                gameplay::actor::ParticleFxAsset loaded{};
                if (gameplay::actor::load_vfx_asset(p, loaded)) {
                    it = fx_studio_.cache.emplace(key, std::move(loaded)).first;
                }
            }
            if (it != fx_studio_.cache.end()) {
                emit_vfx_asset(it->second, pos, scale);
                return true;
            }
        }
        // 2. Fallback to built-in VfxPreset names
        const auto preset = gameplay::actor::vfx_preset_from_name(spec);
        if (preset != gameplay::actor::VfxPreset::Count) {
            emit_actor_vfx_preset(preset, pos, scale);
            return true;
        }
        return false;
    }

    void draw_particle_fx_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui,
                                        const platform::Input& input, const renderer::Camera& cam,
                                        f32 sc, bool focused, bool lmb_dbl) {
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
        const Vec4 col_fx = Vec4{0.98f, 0.58f, 0.22f, 1.0f};

        const std::string title = std::format("NOVA Particle FX Studio  —  {}{}",
                                              fx_studio_.asset.name, fx_studio_.dirty ? " *" : "");
        if (!uictx.begin_floating_window(win_particle_fx_studio_, title, renderer::UiIcon::Sun, col_fx,
                                         floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }

        // Auto-loop live preview at cam.target while open!
        if (fx_studio_.auto_preview) {
            const f32 interval = std::max(0.20f, fx_studio_.asset.loop_interval);
            if (ui_time_sec_ - fx_studio_.last_preview_time >= interval) {
                fx_studio_.last_preview_time = ui_time_sec_;
                emit_vfx_asset(fx_studio_.asset, cam.target, 1.0f);
            }
        }

        const f32 cx = uictx.x;
        const f32 cw = uictx.w;
        ParticleFxAsset& fx = fx_studio_.asset;
        bool changed = false;

        // ---- 1. Top Action Bar: Name | Save .nova.fx.json | Load Selected | Preview | Auto-Loop ----
        {
            const f32 bh = 25.0f * sc;
            const f32 act_w = 246.0f * sc;
            const f32 name_w = std::max(100.0f * sc, cw - act_w - 6.0f * sc);
            if (uictx.text_input_box(9680u, cx, uictx.y, name_w, bh, fx.name, "Effect Name...",
                                     input, focused_text_id, false, nullptr, ui_time_sec_)) {
                changed = true;
            }
            f32 ax = cx + name_w + 6.0f * sc;
            if (uictx.button_at(ax, uictx.y, 76.0f * sc, bh, "> Preview", true, col_green, 10.2f,
                                "Emit this particle effect at the viewport target")) {
                emit_vfx_asset(fx, cam.target, 1.0f);
            }
            ax += 80.0f * sc;
            if (uictx.button_at(ax, uictx.y, 76.0f * sc, bh,
                                fx_studio_.auto_preview ? "Loop: ON" : "Auto-Loop",
                                fx_studio_.auto_preview, col_amber, 10.0f,
                                "Continuously re-emit this effect at viewport target while editing")) {
                fx_studio_.auto_preview = !fx_studio_.auto_preview;
                fx_studio_.last_preview_time = -10.0f;
            }
            ax += 80.0f * sc;
            if (uictx.button_at(ax, uictx.y, 86.0f * sc, bh, "Save .fx", fx_studio_.dirty, col_fx, 10.2f,
                                "Save as .nova.fx.json in assets/fx/")) {
                std::string fname = fx.name.empty() ? "custom_fx" : fx.name;
                for (char& ch : fname) {
                    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                                    (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
                    if (!ok) ch = '_';
                }
                const std::filesystem::path save_p = !fx_studio_.file_path.empty()
                    ? fx_studio_.file_path
                    : (asset_vfs_.root() / "fx" / (fname + ".nova.fx.json"));
                std::string err;
                if (save_vfx_asset(save_p, fx, &err)) {
                    fx_studio_.file_path = save_p;
                    std::error_code ec;
                    const auto rel = std::filesystem::relative(save_p, asset_vfs_.root(), ec);
                    fx_studio_.rel_path = (!ec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0)
                                              ? rel.generic_string() : save_p.generic_string();
                    fx_studio_.cache[fx_studio_.rel_path] = fx;
                    fx_studio_.dirty = false;
                    asset_vfs_.request_rescan();
                    toast("Saved Particle FX -> " + save_p.filename().string());
                } else {
                    toast("Save FX failed: " + err);
                }
            }
            uictx.y += bh + 6.0f * sc;
        }

        // File status + Load selected .nova.fx.json from Content Browser + New
        {
            const f32 bh = 21.0f * sc;
            const bool sel_is_fx = cb_selected_rel_.ends_with(".nova.fx.json");
            const std::string p_lbl = fx_studio_.rel_path.empty()
                ? "Unsaved (saves to assets/fx/<name>.nova.fx.json)"
                : ("File: " + fx_studio_.rel_path);
            ui.text(cx + 2.0f * sc, uictx.text_y(uictx.y, bh, 9.6f * sc),
                    renderer::ui_fit_label(ui, p_lbl, 9.6f * sc, cw - 170.0f * sc), 9.6f * sc, col_muted);
            if (uictx.button_at(cx + cw - 164.0f * sc, uictx.y, 112.0f * sc, bh,
                                sel_is_fx ? "Load Selected .fx" : "Select .fx in CB",
                                sel_is_fx, col_accent, 9.5f) && sel_is_fx) {
                open_particle_fx_file(asset_vfs_.root() / std::filesystem::path(cb_selected_rel_));
            }
            if (uictx.button_at(cx + cw - 48.0f * sc, uictx.y, 48.0f * sc, bh, "New", false, col_muted, 9.5f)) {
                fx_studio_.asset = make_vfx_starter(VfxStarterTemplate::DustPuff);
                fx_studio_.asset.name = "NewEffect";
                fx_studio_.file_path.clear();
                fx_studio_.rel_path.clear();
                fx_studio_.dirty = true;
            }
            uictx.y += bh + 6.0f * sc;
        }

        // ---- 2. 1-Click Starter Templates (2 rows of 4) ----
        ui.text(cx, uictx.y, "STARTER TEMPLATES", 9.8f * sc, col_fx);
        uictx.y += 14.0f * sc;
        {
            const f32 tw = (cw - 12.0f * sc) * 0.25f;
            const f32 th = 21.0f * sc;
            for (u8 i = 0; i < static_cast<u8>(VfxStarterTemplate::Count); ++i) {
                const auto tpl = static_cast<VfxStarterTemplate>(i);
                const f32 tx = cx + static_cast<f32>(i % 4u) * (tw + 4.0f * sc);
                const f32 ty = uictx.y + static_cast<f32>(i / 4u) * (th + 4.0f * sc);
                if (uictx.button_at(tx, ty, tw, th, vfx_starter_name(tpl), false, col_fx, 9.6f)) {
                    fx = make_vfx_starter(tpl);
                    fx_studio_.file_path.clear();
                    fx_studio_.rel_path.clear();
                    fx_studio_.dirty = true;
                    emit_vfx_asset(fx, cam.target, 1.0f);
                }
            }
            uictx.y += (th + 4.0f * sc) * 2.0f + 4.0f * sc;
        }

        // ---- 3. Volumetric Billow / Smoke / Fire / Dust Layer ----
        if (uictx.collapsing_section("Volumetric Billow / Smoke / Fire Layer", renderer::UiIcon::Cloud, fx_studio_.sec_billow, col_fx)) {
            f32 b_cnt = static_cast<f32>(fx.billow.count);
            if (uictx.property_slider(9701u, "Puff Count", b_cnt, 0.0f, 64.0f, col_fx, "%.0f")) {
                fx.billow.count = static_cast<u32>(std::round(b_cnt));
                changed = true;
            }
            changed |= uictx.property_slider(9702u, "Spawn Radius",  fx.billow.spawn_radius, 0.0f, 4.0f, col_fx, "%.2f m");
            changed |= uictx.property_slider(9703u, "Speed Min",     fx.billow.speed_min,    0.0f, 16.0f, col_accent, "%.2f m/s");
            changed |= uictx.property_slider(9704u, "Speed Max",     fx.billow.speed_max,    0.0f, 20.0f, col_accent, "%.2f m/s");
            changed |= uictx.property_slider(9705u, "Upward Min",    fx.billow.upward_min,  -4.0f, 12.0f, col_green, "%.2f m/s");
            changed |= uictx.property_slider(9706u, "Upward Max",    fx.billow.upward_max,  -2.0f, 16.0f, col_green, "%.2f m/s");
            changed |= uictx.property_slider(9707u, "Start Radius",  fx.billow.radius_start, 0.05f, 3.0f, col_amber, "%.2f m");
            changed |= uictx.property_slider(9708u, "End Radius",    fx.billow.radius_end,   0.10f, 5.5f, col_amber, "%.2f m");
            changed |= uictx.property_slider(9709u, "Life Min",      fx.billow.life_min,     0.15f, 10.0f, col_muted, "%.2f s");
            changed |= uictx.property_slider(9710u, "Life Max",      fx.billow.life_max,     0.20f, 14.0f, col_muted, "%.2f s");
            changed |= uictx.property_slider(9711u, "Opacity",       fx.billow.opacity,      0.05f, 1.0f, col_text, "%.2f");

            // RGB HDR Tint + Swatch
            ui.rect_rounded(cx, uictx.y, cw, 16.0f * sc, 4.0f * sc,
                            {std::clamp(fx.billow.tint.x, 0.0f, 1.0f),
                             std::clamp(fx.billow.tint.y, 0.0f, 1.0f),
                             std::clamp(fx.billow.tint.z, 0.0f, 1.0f), 1.0f}, col_border, 1.0f * sc);
            uictx.y += 20.0f * sc;
            changed |= uictx.property_slider(9712u, "Tint R (HDR)", fx.billow.tint.x, 0.0f, 2.0f, Vec4{0.96f, 0.30f, 0.32f, 1.0f}, "%.2f");
            changed |= uictx.property_slider(9713u, "Tint G (HDR)", fx.billow.tint.y, 0.0f, 2.0f, Vec4{0.28f, 0.90f, 0.44f, 1.0f}, "%.2f");
            changed |= uictx.property_slider(9714u, "Tint B (HDR)", fx.billow.tint.z, 0.0f, 2.0f, Vec4{0.30f, 0.62f, 1.00f, 1.0f}, "%.2f");

            changed |= uictx.toggle_row("Shockwave Ground Ring", fx.billow.shockwave_ring, col_fx);
            if (fx.billow.shockwave_ring) {
                changed |= uictx.property_slider(9715u, "Ring Start R", fx.billow.ring_r0, 0.1f, 4.0f, col_fx, "%.2f m");
                changed |= uictx.property_slider(9716u, "Ring End R",   fx.billow.ring_r1, 0.5f, 12.0f, col_fx, "%.2f m");
                changed |= uictx.property_slider(9717u, "Ring Life",    fx.billow.ring_life, 0.2f, 6.0f, col_muted, "%.2f s");
            }
        }

        // ---- 4. 3D Physical Chips / Sparks / Debris Layer ----
        if (uictx.collapsing_section("3D Physical Chips / Sparks Layer", renderer::UiIcon::Physics, fx_studio_.sec_chips, col_amber)) {
            f32 c_cnt = static_cast<f32>(fx.chips.count);
            if (uictx.property_slider(9721u, "Chip Count", c_cnt, 0.0f, 128.0f, col_amber, "%.0f")) {
                fx.chips.count = static_cast<u32>(std::round(c_cnt));
                changed = true;
            }
            changed |= uictx.property_slider(9722u, "Spawn Radius", fx.chips.spawn_radius, 0.0f, 4.0f, col_amber, "%.2f m");
            changed |= uictx.property_slider(9723u, "Speed Min",    fx.chips.speed_min,    0.0f, 20.0f, col_accent, "%.2f m/s");
            changed |= uictx.property_slider(9724u, "Speed Max",    fx.chips.speed_max,    0.0f, 25.0f, col_accent, "%.2f m/s");
            changed |= uictx.property_slider(9725u, "Upward Min",   fx.chips.upward_min,  -4.0f, 15.0f, col_green, "%.2f m/s");
            changed |= uictx.property_slider(9726u, "Upward Max",   fx.chips.upward_max,  -2.0f, 20.0f, col_green, "%.2f m/s");
            changed |= uictx.property_slider(9727u, "Size Min",     fx.chips.scale_min,    0.01f, 0.25f, col_fx, "%.3f m");
            changed |= uictx.property_slider(9728u, "Size Max",     fx.chips.scale_max,    0.015f, 0.35f, col_fx, "%.3f m");
            changed |= uictx.property_slider(9729u, "Life Min",     fx.chips.life_min,     0.3f, 15.0f, col_muted, "%.1f s");
            changed |= uictx.property_slider(9730u, "Life Max",     fx.chips.life_max,     0.5f, 20.0f, col_muted, "%.1f s");

            ui.rect_rounded(cx, uictx.y, cw, 16.0f * sc, 4.0f * sc,
                            {std::clamp(fx.chips.tint.x, 0.0f, 1.0f),
                             std::clamp(fx.chips.tint.y, 0.0f, 1.0f),
                             std::clamp(fx.chips.tint.z, 0.0f, 1.0f), 1.0f}, col_border, 1.0f * sc);
            uictx.y += 20.0f * sc;
            changed |= uictx.property_slider(9731u, "Chip R (HDR)", fx.chips.tint.x, 0.0f, 2.0f, Vec4{0.96f, 0.30f, 0.32f, 1.0f}, "%.2f");
            changed |= uictx.property_slider(9732u, "Chip G (HDR)", fx.chips.tint.y, 0.0f, 2.0f, Vec4{0.28f, 0.90f, 0.44f, 1.0f}, "%.2f");
            changed |= uictx.property_slider(9733u, "Chip B (HDR)", fx.chips.tint.z, 0.0f, 2.0f, Vec4{0.30f, 0.62f, 1.00f, 1.0f}, "%.2f");
        }

        // ---- 5. Playback & Loop ----
        if (uictx.collapsing_section("Playback & Loop", renderer::UiIcon::Play, fx_studio_.sec_playback, col_green)) {
            changed |= uictx.toggle_row("Loop Emitter", fx.loop, col_green);
            changed |= uictx.property_slider(9740u, "Loop Interval", fx.loop_interval, 0.15f, 6.0f, col_green, "%.2f s");
        }

        if (changed) {
            fx_studio_.dirty = true;
            if (fx.billow.speed_max < fx.billow.speed_min) fx.billow.speed_max = fx.billow.speed_min;
            if (fx.billow.upward_max < fx.billow.upward_min) fx.billow.upward_max = fx.billow.upward_min;
            if (fx.billow.life_max < fx.billow.life_min) fx.billow.life_max = fx.billow.life_min;
            if (fx.chips.speed_max < fx.chips.speed_min) fx.chips.speed_max = fx.chips.speed_min;
            if (fx.chips.upward_max < fx.chips.upward_min) fx.chips.upward_max = fx.chips.upward_min;
            if (fx.chips.scale_max < fx.chips.scale_min) fx.chips.scale_max = fx.chips.scale_min;
            if (fx.chips.life_max < fx.chips.life_min) fx.chips.life_max = fx.chips.life_min;
        }

        uictx.end_floating_window(win_particle_fx_studio_);
    }
