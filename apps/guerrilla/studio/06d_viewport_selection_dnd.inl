        // ---- Live Isolate / Solo Mode Top-Center Pill (1-click exit or [I] shortcut!)
        if (solo_active_ && !headless_capture) {
            const std::string iso_txt = std::format("ISOLATED: {}  |  [I] EXIT  |  ALT+RMB ORBIT",
                                                    solo_target_name_.empty() ? "Object" : solo_target_name_);
            const f32 iso_fs = 13.0f * sc;
            const f32 iso_tw = ui.measure_text(iso_txt, iso_fs);
            const f32 iso_w = iso_tw + 32.0f * sc;
            const f32 iso_h = 30.0f * sc;
            const f32 iso_x = vp_x0 + ((vp_x1 - vp_x0) - iso_w) * 0.5f;
            const f32 iso_y = top_h + 12.0f * sc;
            const bool iso_hov = mx >= iso_x && mx <= iso_x + iso_w && my >= iso_y && my <= iso_y + iso_h;
            ui.rect_rounded(iso_x, iso_y, iso_w, iso_h, 15.0f * sc,
                            iso_hov ? Vec4{0.18f, 0.14f, 0.05f, 0.94f} : Vec4{0.08f, 0.07f, 0.04f, 0.88f},
                            {1.00f, 0.74f, 0.24f, 0.90f}, 1.4f * sc);
            ui.text(iso_x + 16.0f * sc, iso_y + 7.5f * sc, iso_txt, iso_fs, {1.00f, 0.86f, 0.44f, 1.0f});
            if (iso_hov) {
                pointer_over_ui_ = true;
                if (lmb_press) solo_selected(world);
            }
        }

        // ---- 1B. NOVA PRO TERRAIN LIVE 3D BRUSH SCULPTING & PAINTING OVERLAY ----
        if (terrain_sculpt_.active) {
            const bool valid_terrain_sel = editor_mode && !mesh_edit.active && !pose_ui_.active &&
                                           selected >= 0 && selected < static_cast<int>(entities.size()) &&
                                           entities[static_cast<usize>(selected)].kind == EntityKind::Terrain &&
                                           entities[static_cast<usize>(selected)].visible &&
                                           !entities[static_cast<usize>(selected)].locked;
            if (!valid_terrain_sel || input.was_pressed(platform::Key::Escape)) {
                terrain_sculpt_.active = false;
                terrain_sculpt_.stroke_active = false;
                terrain_sculpt_.ramp_dragging = false;
                terrain_sculpt_.hover_valid = false;
                if (valid_terrain_sel) toast("Exited Terrain Sculpt Mode");
            } else {
                CraftEntity& tent = entities[static_cast<usize>(selected)];
                TerrainRuntime* tr = ensure_terrain_runtime(world, tent);
                const bool inside_vp_sc = (mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h);

                // Brush size live hotkeys: '-' shrinks, '=' grows
                if (focused_text_id == 0u && input.was_pressed_or_repeat(platform::Key::Minus)) {
                    terrain_sculpt_.brush.radius = std::clamp(terrain_sculpt_.brush.radius * 0.85f, 1.0f, 45.0f);
                }
                if (focused_text_id == 0u && input.was_pressed_or_repeat(platform::Key::Equal)) {
                    terrain_sculpt_.brush.radius = std::clamp(terrain_sculpt_.brush.radius * 1.18f, 1.0f, 45.0f);
                }

                // Top-center active Sculpt Mode HUD pill with clickable Exit button
                {
                    const auto bkind = terrain_sculpt_.brush.kind;
                    const char* bname = world::TerrainHeightfield::brush_name(bkind);
                    std::string hud_txt;
                    if (bkind == world::TerrainBrushKind::Paint) {
                        hud_txt = std::format("TERRAIN PAINT: {}  |  R: {:.1f}m  |  -/= Size  |  Ctrl+Z Undo",
                                              world::TerrainHeightfield::layer_name(terrain_sculpt_.brush.paint_layer),
                                              terrain_sculpt_.brush.radius);
                    } else if (bkind == world::TerrainBrushKind::Ramp) {
                        hud_txt = std::format("TERRAIN RAMP: Drag A->B  |  Width: {:.1f}m  |  Ctrl+Z Undo",
                                              terrain_sculpt_.brush.ramp_width * 2.0f);
                    } else {
                        hud_txt = std::format("TERRAIN SCULPT: {}  |  R: {:.1f}m  |  Shift Invert/Smooth  |  -/= Size  |  Ctrl+Z Undo",
                                              bname, terrain_sculpt_.brush.radius);
                    }
                    const f32 hfs = 12.2f * sc;
                    const f32 exit_w = 78.0f * sc;
                    const f32 pill_w = ui.measure_text(hud_txt, hfs) + exit_w + 36.0f * sc;
                    const f32 pill_h = 30.0f * sc;
                    const f32 pill_x = m_x + (m_w - pill_w) * 0.5f;
                    const f32 pill_y = m_y + 12.0f * sc;
                    ui.rect_rounded(pill_x, pill_y, pill_w, pill_h, 7.0f * sc,
                                    {0.07f, 0.13f, 0.15f, 0.92f}, {0.22f, 0.88f, 0.72f, 0.92f}, 1.4f * sc);
                    ui.text(pill_x + 12.0f * sc, pill_y + 8.0f * sc, hud_txt, hfs, {0.82f, 0.98f, 0.92f, 1.0f});
                    const f32 ex = pill_x + pill_w - exit_w - 6.0f * sc;
                    const f32 ey = pill_y + 4.0f * sc;
                    const f32 eh = pill_h - 8.0f * sc;
                    const bool ex_hov = (mx >= ex && mx <= ex + exit_w && my >= ey && my <= ey + eh);
                    ui.rect_rounded(ex, ey, exit_w, eh, 5.0f * sc,
                                    ex_hov ? Vec4{0.82f, 0.28f, 0.28f, 0.95f} : Vec4{0.22f, 0.28f, 0.34f, 0.92f},
                                    {0.90f, 0.42f, 0.42f, 0.75f}, 1.0f * sc);
                    const f32 elw = ui.measure_text("Exit [Esc]", 10.5f * sc);
                    ui.text(ex + (exit_w - elw) * 0.5f, ey + 5.0f * sc, "Exit [Esc]", 10.5f * sc, {0.98f, 0.96f, 0.96f, 1.0f});
                    if (mx >= pill_x && mx <= pill_x + pill_w && my >= pill_y && my <= pill_y + pill_h) {
                        pointer_over_ui_ = true;
                        if (ex_hov && lmb_press) {
                            terrain_sculpt_.active = false;
                            terrain_sculpt_.stroke_active = false;
                            terrain_sculpt_.ramp_dragging = false;
                        }
                    }
                }

                if (tr && !tr->hf.empty() && inside_vp_sc && !pointer_over_ui_) {
                    Vec3 ro{}, rd{};
                    screen_ray(mx, my, ro, rd);
                    const f32 sx = std::max(0.05f, tent.scale.x);
                    const f32 sy = std::max(0.05f, tent.scale.y);
                    const f32 sz = std::max(0.05f, tent.scale.z);
                    const Vec3 ro_l{(ro.x - tent.position.x) / sx, (ro.y - tent.position.y) / sy, (ro.z - tent.position.z) / sz};
                    const Vec3 rd_raw{rd.x / sx, rd.y / sy, rd.z / sz};
                    const f32 rd_len = math::length(rd_raw);
                    const Vec3 rd_l = (rd_len > 1e-6f) ? (rd_raw * (1.0f / rd_len)) : Vec3{0.0f, -1.0f, 0.0f};

                    Vec3 hit_l{};
                    terrain_sculpt_.hover_valid = tr->hf.raycast(ro_l, rd_l, 3000.0f, hit_l);
                    if (terrain_sculpt_.hover_valid) {
                        terrain_sculpt_.hover_local = hit_l;
                        terrain_sculpt_.hover_world = {
                            tent.position.x + hit_l.x * sx,
                            tent.position.y + hit_l.y * sy,
                            tent.position.z + hit_l.z * sz
                        };
                        terrain_sculpt_.hover_normal = tr->hf.sample_normal(hit_l.x, hit_l.z);

                        // Choose vivid color-coded 3D brush ring accent
                        Vec4 ring_col{0.20f, 0.94f, 0.86f, 0.95f};
                        switch (terrain_sculpt_.brush.kind) {
                        case world::TerrainBrushKind::Raise:   ring_col = {0.22f, 0.96f, 0.72f, 0.96f}; break;
                        case world::TerrainBrushKind::Lower:   ring_col = {0.98f, 0.42f, 0.36f, 0.96f}; break;
                        case world::TerrainBrushKind::Smooth:  ring_col = {0.42f, 0.76f, 1.00f, 0.96f}; break;
                        case world::TerrainBrushKind::Flatten: ring_col = {1.00f, 0.82f, 0.28f, 0.96f}; break;
                        case world::TerrainBrushKind::Terrace: ring_col = {0.96f, 0.64f, 0.24f, 0.96f}; break;
                        case world::TerrainBrushKind::Noise:   ring_col = {0.78f, 0.48f, 1.00f, 0.96f}; break;
                        case world::TerrainBrushKind::Erode:   ring_col = {0.94f, 0.52f, 0.24f, 0.96f}; break;
                        case world::TerrainBrushKind::Ramp:    ring_col = {1.00f, 0.88f, 0.34f, 0.98f}; break;
                        case world::TerrainBrushKind::Paint:
                            switch (terrain_sculpt_.brush.paint_layer) {
                            case world::TerrainLayer::Grass: ring_col = {0.32f, 0.92f, 0.36f, 0.98f}; break;
                            case world::TerrainLayer::Dirt:  ring_col = {0.86f, 0.60f, 0.34f, 0.98f}; break;
                            case world::TerrainLayer::Rock:  ring_col = {0.68f, 0.74f, 0.82f, 0.98f}; break;
                            case world::TerrainLayer::Snow:  ring_col = {0.94f, 0.98f, 1.00f, 0.98f}; break;
                            default: break;
                            }
                            break;
                        default: break;
                        }

                        const f32 rad = (terrain_sculpt_.brush.kind == world::TerrainBrushKind::Ramp)
                                            ? terrain_sculpt_.brush.ramp_width
                                            : terrain_sculpt_.brush.radius;
                        auto draw_terrain_ring = [&](f32 cx, f32 cz, f32 r_m, f32 thick, Vec4 col) {
                            constexpr int kSegs = 48;
                            Vec2 prev{};
                            bool prev_ok = false;
                            for (int s = 0; s <= kSegs; ++s) {
                                const f32 ang = (static_cast<f32>(s) / static_cast<f32>(kSegs)) * 2.0f * math::kPi;
                                const f32 px = cx + std::cos(ang) * r_m;
                                const f32 pz = cz + std::sin(ang) * r_m;
                                const f32 py = tr->hf.sample_height(px, pz) + 0.08f;
                                const Vec3 wp{tent.position.x + px * sx, tent.position.y + py * sy, tent.position.z + pz * sz};
                                Vec2 sp{};
                                const bool ok = project_3d(wp, sp);
                                if (ok && prev_ok) ui.line(prev.x, prev.y, sp.x, sp.y, thick * sc, col);
                                prev = sp;
                                prev_ok = ok;
                            }
                        };

                        if (viewport_layout != ViewportLayout::Single) ui.push_clip(m_x, m_y, m_w, m_h);
                        // Outer full radius ring + inner falloff core ring
                        draw_terrain_ring(hit_l.x, hit_l.z, rad, 2.4f, ring_col);
                        const f32 inner_r = rad * (terrain_sculpt_.brush.falloff == world::TerrainFalloff::Plateau ? 0.55f : 0.42f);
                        draw_terrain_ring(hit_l.x, hit_l.z, inner_r, 1.2f, {ring_col.x, ring_col.y, ring_col.z, 0.45f});

                        // Center surface normal spike
                        Vec2 c0{}, c1{};
                        const Vec3 nw = terrain_sculpt_.hover_world + terrain_sculpt_.hover_normal * std::clamp(rad * 0.35f, 0.8f, 4.5f);
                        if (project_3d(terrain_sculpt_.hover_world + Vec3{0, 0.06f, 0}, c0) && project_3d(nw, c1)) {
                            ui.line(c0.x, c0.y, c1.x, c1.y, 2.2f * sc, ring_col);
                            ui.rect(c0.x - 3.0f * sc, c0.y - 3.0f * sc, 6.0f * sc, 6.0f * sc, ring_col);
                        }

                        // Handle live brush stroke / ramp drag on LMB (never while RMB camera-flying!)
                        const bool rmb_cam = input.is_down(platform::MouseButton::Right);
                        if (!rmb_cam) {
                            if (terrain_sculpt_.brush.kind == world::TerrainBrushKind::Ramp) {
                                if (lmb_press) {
                                    terrain_sculpt_.ramp_dragging = true;
                                    terrain_sculpt_.ramp_start_local = {hit_l.x, hit_l.z};
                                    terrain_sculpt_.ramp_end_local = {hit_l.x, hit_l.z};
                                    terrain_sculpt_.ramp_end_valid = true;
                                }
                                if (terrain_sculpt_.ramp_dragging && lmb_down) {
                                    terrain_sculpt_.ramp_end_local = {hit_l.x, hit_l.z};
                                    // Draw live 3D terrain-conforming ramp preview corridor
                                    const Vec2 a = terrain_sculpt_.ramp_start_local;
                                    const Vec2 b = terrain_sculpt_.ramp_end_local;
                                    const Vec2 d{b.x - a.x, b.y - a.y};
                                    const f32 len = std::hypot(d.x, d.y);
                                    if (len > 0.25f) {
                                        const Vec2 perp{-d.y / len, d.x / len};
                                        const f32 hw = terrain_sculpt_.brush.ramp_width;
                                        auto draw_rail = [&](f32 off, f32 thick, Vec4 col) {
                                            constexpr int kSteps = 24;
                                            Vec2 prev{};
                                            bool pok = false;
                                            for (int k = 0; k <= kSteps; ++k) {
                                                const f32 t = static_cast<f32>(k) / static_cast<f32>(kSteps);
                                                const f32 px = math::lerp(a.x, b.x, t) + perp.x * off;
                                                const f32 pz = math::lerp(a.y, b.y, t) + perp.y * off;
                                                const f32 py = tr->hf.sample_height(px, pz) + 0.14f;
                                                Vec2 sp{};
                                                const bool ok = project_3d({tent.position.x + px * sx, tent.position.y + py * sy, tent.position.z + pz * sz}, sp);
                                                if (ok && pok) ui.line(prev.x, prev.y, sp.x, sp.y, thick * sc, col);
                                                prev = sp; pok = ok;
                                            }
                                        };
                                        draw_rail(0.0f, 2.8f, {1.00f, 0.92f, 0.35f, 0.98f});
                                        draw_rail(hw, 2.0f, {1.00f, 0.72f, 0.20f, 0.85f});
                                        draw_rail(-hw, 2.0f, {1.00f, 0.72f, 0.20f, 0.85f});
                                    }
                                }
                                if (terrain_sculpt_.ramp_dragging && !lmb_down) {
                                    terrain_sculpt_.ramp_dragging = false;
                                    const Vec2 d{terrain_sculpt_.ramp_end_local.x - terrain_sculpt_.ramp_start_local.x,
                                                 terrain_sculpt_.ramp_end_local.y - terrain_sculpt_.ramp_start_local.y};
                                    if (std::hypot(d.x, d.y) > 0.5f) {
                                        tr->hf.push_undo();
                                        const auto dirty = tr->hf.apply_ramp(terrain_sculpt_.ramp_start_local,
                                                                             terrain_sculpt_.ramp_end_local,
                                                                             terrain_sculpt_.brush.ramp_width,
                                                                             std::clamp(terrain_sculpt_.brush.strength, 0.15f, 1.0f),
                                                                             terrain_sculpt_.brush.ramp_paint_dirt);
                                        sync_terrain_dirty(world, tent, dirty);
                                        world.invalidate_contact_ao();
                                        scene_dirty = true;
                                        toast("Sculpted Graded Ramp / Road");
                                    }
                                }
                            } else {
                                if (lmb_press) {
                                    tr->hf.push_undo();
                                    terrain_sculpt_.stroke_active = true;
                                    ++terrain_sculpt_.stroke_counter;
                                    const bool alt_h = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);
                                    if (terrain_sculpt_.brush.kind == world::TerrainBrushKind::Flatten && !alt_h) {
                                        terrain_sculpt_.brush.target_height = hit_l.y;
                                    }
                                }
                                if (terrain_sculpt_.stroke_active && lmb_down) {
                                    const bool shift_h = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
                                    world::TerrainBrushSettings active_b = terrain_sculpt_.brush;
                                    bool invert = false;
                                    if (shift_h) {
                                        if (active_b.kind == world::TerrainBrushKind::Raise ||
                                            active_b.kind == world::TerrainBrushKind::Lower ||
                                            active_b.kind == world::TerrainBrushKind::Noise) {
                                            invert = true;
                                        } else if (active_b.kind != world::TerrainBrushKind::Paint) {
                                            active_b.kind = world::TerrainBrushKind::Smooth;
                                        }
                                    }
                                    const auto dirty = tr->hf.apply_brush(hit_l.x, hit_l.z, active_b,
                                                                          std::clamp(dt, 0.004f, 0.05f),
                                                                          invert, terrain_sculpt_.stroke_counter);
                                    sync_terrain_dirty(world, tent, dirty);
                                    scene_dirty = true;
                                }
                            }
                        }

                        if (viewport_layout != ViewportLayout::Single) ui.pop_clip();
                    }
                }
                if (!lmb_down && terrain_sculpt_.stroke_active) {
                    terrain_sculpt_.stroke_active = false;
                    world.invalidate_contact_ao();
                }
                if (!lmb_down && terrain_sculpt_.ramp_dragging && !inside_vp_sc) {
                    terrain_sculpt_.ramp_dragging = false;
                }
            }
        }

        // ---- 1D. UNIVERSAL EYEDROPPER (SUCTION PICKER) VIEWPORT INTERACTION & HUD OVERLAY ----
        const bool inside_main_vp = (mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h);
        const bool eyedropper_active = (eyedropper_mode_ != EyedropperMode::None);
        if (eyedropper_active) {
            if (input.was_pressed(platform::Key::Escape) || rmb_short_click) {
                eyedropper_mode_ = EyedropperMode::None;
                eyedropper_owner_idx_ = -1;
                eyedropper_hover_idx_ = -1;
                toast("Eyedropper cancelled");
            } else {
                // Live hover raycast in 3D Viewport so user sees EXACTLY what they are about to suck/pick!
                eyedropper_hover_idx_ = -1;
                if (inside_main_vp && !pointer_over_ui_) {
                    Vec3 ro, rd;
                    screen_ray(mx, my, ro, rd);
                    f32 best_t = 1e9f;
                    int best_layer = 99;
                    for (usize i = 0; i < entities.size(); ++i) {
                        if (static_cast<int>(i) == eyedropper_owner_idx_) continue;
                        const auto& e = entities[i];
                        if (!e.visible || (!clay_scene && e.is_static_village) || e.kind == EntityKind::Terrain) continue;
                        // Screen-space helper pick for PlayerPawn / lights / emitters
                        if (e.kind == EntityKind::PlayerPawn || e.kind == EntityKind::PointLight ||
                            e.kind == EntityKind::RigidEmitter || e.kind == EntityKind::Disintegrator) {
                            Vec2 sp{};
                            if (project_3d(e.world_center(), sp) && std::hypot(mx - sp.x, my - sp.y) <= 22.0f * sc) {
                                const f32 d = std::max(0.1f, math::length(e.world_center() - cam.position));
                                if (0 < best_layer || (0 == best_layer && d < best_t)) {
                                    best_layer = 0; best_t = d; eyedropper_hover_idx_ = static_cast<int>(i);
                                }
                                continue;
                            }
                        }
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
                        const f32 ep_pad = (e.kind == EntityKind::PlayerPawn) ? 0.25f : 0.04f;
                        const Vec3 he{std::abs(e.half_extents.x * e.scale.x) + ep_pad,
                                      std::abs(e.half_extents.y * e.scale.y) + ep_pad,
                                      std::abs(e.half_extents.z * e.scale.z) + ep_pad};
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
                        if (!hit || t_far < 0.05f) continue;
                        const bool is_ground = (e.kind == EntityKind::Plane) ||
                                               ((e.half_extents.y * std::abs(e.scale.y) < 0.35f) && (e.bounding_radius() > 10.0f));
                        const int layer = (t_near < 0.05f) ? 2 : (is_ground ? 1 : 0);
                        const f32 hit_t = (t_near < 0.05f) ? t_far : t_near;
                        if (layer < best_layer || (layer == best_layer && hit_t < best_t)) {
                            best_layer = layer;
                            best_t = hit_t;
                            eyedropper_hover_idx_ = static_cast<int>(i);
                        }
                    }

                    // Draw 3D highlight reticle around hovered target!
                    if (eyedropper_hover_idx_ >= 0 && eyedropper_hover_idx_ < static_cast<int>(entities.size())) {
                        const auto& he = entities[static_cast<usize>(eyedropper_hover_idx_)];
                        Vec2 sp{};
                        if (project_3d(he.world_center(), sp)) {
                            const f32 r1 = 18.0f * sc;
                            const f32 r2 = 24.0f * sc;
                            ui.rect_rounded(sp.x - r1, sp.y - r1, r1 * 2.0f, r1 * 2.0f, r1, {0.0f, 0.0f, 0.0f, 0.0f}, {0.22f, 0.96f, 0.90f, 0.95f}, 2.2f * sc);
                            ui.rect_rounded(sp.x - r2, sp.y - r2, r2 * 2.0f, r2 * 2.0f, r2, {0.0f, 0.0f, 0.0f, 0.0f}, {0.98f, 0.78f, 0.28f, 0.72f}, 1.2f * sc);
                        }
                        if (lmb_press && !eyedropper_started_this_frame_) {
                            complete_eyedropper_pick(eyedropper_hover_idx_, world);
                        }
                    }
                }

                // Sleek Top Viewport Banner + Floating Pipette Cursor Label!
                if (eyedropper_mode_ != EyedropperMode::None) {
                    const f32 flbl = renderer::kNovaStudioTheme.font_label * sc;
                    const f32 fcap = renderer::kNovaStudioTheme.font_caption * sc;
                    const char* mode_lbl =
                        (eyedropper_mode_ == EyedropperMode::DisintegratorTarget) ? "DISSOLVE TARGET" :
                        (eyedropper_mode_ == EyedropperMode::EmitterSourceMesh)   ? "EMITTER SOURCE MESH" :
                        (eyedropper_mode_ == EyedropperMode::EmitterSurfaceMesh)  ? "EMITTER SURFACE MESH" :
                                                                                    "COPY ENTITY TAG";
                    const std::string banner = (eyedropper_hover_idx_ >= 0 && eyedropper_hover_idx_ < static_cast<int>(entities.size()))
                        ? std::format("EYEDROPPER [{}]: Click '{}' (Tag: {})  |  Or click in Outliner  |  [Esc] Cancel",
                                      mode_lbl,
                                      entities[static_cast<usize>(eyedropper_hover_idx_)].name,
                                      entities[static_cast<usize>(eyedropper_hover_idx_)].tag)
                        : std::format("EYEDROPPER [{}]: Click any Character or Object in Viewport / Outliner  |  [Esc] Cancel", mode_lbl);
                    const f32 bw = std::min(m_w - 32.0f * sc, ui.measure_text(banner, flbl) + 46.0f * sc);
                    const f32 bh = 30.0f * sc;
                    const f32 bx = m_x + (m_w - bw) * 0.5f;
                    const f32 by = m_y + 14.0f * sc;
                    ui.rect_rounded(bx, by, bw, bh, 8.0f * sc, {0.06f, 0.11f, 0.16f, 0.94f}, {0.22f, 0.96f, 0.90f, 0.95f}, 1.5f * sc);
                    draw_eyedropper_icon(ui, bx + 18.0f * sc, by + bh * 0.5f, 15.0f * sc, {0.22f, 0.96f, 0.90f, 1.0f});
                    ui.text(bx + 34.0f * sc, by + (bh - flbl) * 0.5f - 1.0f * sc,
                            banner, flbl, {0.94f, 0.99f, 1.00f, 1.0f});

                    if (inside_main_vp && !pointer_over_ui_) {
                        draw_eyedropper_icon(ui, mx + 12.0f * sc, my - 12.0f * sc, 16.0f * sc, {0.22f, 0.96f, 0.90f, 1.0f});
                        if (eyedropper_hover_idx_ >= 0 && eyedropper_hover_idx_ < static_cast<int>(entities.size())) {
                            const std::string tip = entities[static_cast<usize>(eyedropper_hover_idx_)].name;
                            const f32 tw = ui.measure_text(tip, fcap) + 14.0f * sc;
                            ui.rect_rounded(mx + 18.0f * sc, my + 8.0f * sc, tw, 20.0f * sc, 5.0f * sc,
                                            {0.05f, 0.08f, 0.12f, 0.92f}, {0.22f, 0.96f, 0.90f, 0.90f}, 1.0f * sc);
                            ui.text(mx + 25.0f * sc, my + 12.0f * sc, tip, fcap, {0.95f, 0.99f, 1.00f, 1.0f});
                        }
                    }
                }
            }
            eyedropper_started_this_frame_ = false;
        }

        // ---- 2. NOVA SMART VIEWPORT SELECTION (True Local-Space OBB + Priority Layers + Click-Through Cycling + RMB Context Menu!)
        // Solves: rotated OBBs, enclosing rooms/sky rings never stealing clicks at t=0.05, floor/backdrop priority,
        // clicking the same spot again cycles cleanly through overlapping objects along the ray,
        // and short Right-Click opens the AAA Object Context Menu without interfering with RMB+WASD camera fly!
        const bool vp_pick_trigger = (lmb_press || rmb_short_click) && !pointer_over_ui_;
        if (editor_mode && !eyedropper_active && !mesh_edit.active && !pose_ui_.active && !terrain_sculpt_.active && !rigid_brush_active && inside_main_vp && vp_pick_trigger && active_gizmo_axis_ < 0 && !modal_transform_active_ && dragging_prefab_ < 0) {
            if (lmb_press) {
                const bool shift_held = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
                const bool ct = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
                vp_box_pending_ = true; vp_box_active_ = false;
                vp_box_x0_ = mx; vp_box_y0_ = my;
                vp_box_mode_ = ct ? 2 : (shift_held ? 1 : 0);
            }
            Vec3 ro, rd;
            screen_ray(mx, my, ro, rd);
            struct PickHit {
                int idx = -1;
                int layer = 0; // 0 = foreground object/light, 1 = ground plane/slab, 2 = enclosing shell (camera inside)
                f32 t = 1e9f;
                f32 t_far = 1e9f;   // exit distance of the entity's oriented box
                f32 radius = 0.0f;  // box size proxy (smaller = more specific object)
            };
            std::vector<PickHit> hits;
            hits.reserve(16);

            for (usize i = 0; i < entities.size(); ++i) {
                const auto& e = entities[i];
                if (!e.visible || e.locked || (!clay_scene && e.is_static_village) || e.kind == EntityKind::Terrain) continue;

                // Screen-space helper pick for PointLight / CineCamera / PlayerPawn / RigidEmitter / Disintegrator
                if (e.kind == EntityKind::PointLight || e.kind == EntityKind::CineCamera ||
                    e.kind == EntityKind::PlayerPawn || e.kind == EntityKind::RigidEmitter ||
                    e.kind == EntityKind::Disintegrator) {
                    Vec2 sp{};
                    if (project_3d(e.world_center(), sp) && std::hypot(mx - sp.x, my - sp.y) <= 15.0f * sc) {
                        const f32 cam_d = std::max(0.1f, math::length(e.world_center() - cam.position));
                        hits.push_back({static_cast<int>(i), 0, cam_d, cam_d, 0.15f});
                        continue;
                    }
                }

                const bool is_ground = (e.kind == EntityKind::Plane) ||
                                       (e.kind == EntityKind::Water && e.bounding_radius() > 10.0f) ||
                                       ((e.half_extents.y * std::abs(e.scale.y) < 0.35f) && (e.bounding_radius() > 10.0f));

                // Transform ray into entity's exact local oriented frame (true OBB at any rotation & scale!)
                const Mat4 rot = e.rotation_matrix();
                const Vec3 c = e.world_center();
                const Vec3 d_w = ro - c;
                // Transpose of orthogonal rotation matrix = inverse rotation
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
                const f32 pick_pad = (e.kind == EntityKind::PointLight || e.kind == EntityKind::CineCamera || e.kind == EntityKind::RigidEmitter) ? 0.14f : 0.03f;
                f32 he_y = std::abs(e.half_extents.y * e.scale.y) + pick_pad;
                if (e.kind == EntityKind::Water) {
                    // Uniformly scaled oceans (e.g. 90x) inflate local wave bounds into 80m-tall boxes of empty air;
                    // clamp vertical pick slab to realistic surface wave height so props above water remain clickable!
                    he_y = std::clamp(he_y, 0.15f, 1.25f);
                }
                const Vec3 he{std::abs(e.half_extents.x * e.scale.x) + pick_pad,
                              he_y,
                              std::abs(e.half_extents.z * e.scale.z) + pick_pad};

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
                if (!hit || t_far < 0.05f) continue;

                // If camera is INSIDE this entity's bounding box (t_near < 0.05), demote it to layer 2 (enclosing shell)
                // using its far exit distance so it NEVER blocks objects inside the room/pavilion!
                const bool cam_inside = (t_near < 0.05f);
                const int layer = cam_inside ? 2 : (is_ground ? 1 : 0);
                const f32 hit_t = cam_inside ? t_far : t_near;
                hits.push_back({static_cast<int>(i), layer, hit_t, t_far, e.bounding_radius()});
            }

            std::sort(hits.begin(), hits.end(), [](const PickHit& a, const PickHit& b) {
                if (a.layer != b.layer) return a.layer < b.layer;
                return a.t < b.t;
            });

            // Nested-object fix: a big object's box is entered first, but its box is mostly EMPTY air. When a clearly
            // smaller object sits inside that box's span along the ray, the user is pointing at the small one, so it
            // must win over the enclosing big one (e.g. a part on a large machine / a prop inside a big mesh).
            if (hits.size() > 1) {
                usize best = 0;
                for (int guard = 0; guard < 8; ++guard) {
                    bool moved = false;
                    for (usize k = 0; k < hits.size(); ++k) {
                        if (k == best || hits[k].layer != hits[best].layer) continue;
                        const PickHit& a = hits[best];
                        const PickHit& b = hits[k];
                        if (b.t >= a.t - 1e-3f && b.t_far <= a.t_far + 1e-3f && b.radius < a.radius * 0.7f) {
                            best = k;
                            moved = true;
                            break;
                        }
                    }
                    if (!moved) break;
                }
                if (best != 0) std::rotate(hits.begin(), hits.begin() + static_cast<std::ptrdiff_t>(best), hits.begin() + static_cast<std::ptrdiff_t>(best) + 1);
            }

            // Interactive Click-to-Detonate / Click-to-Ignite Tools (NOVA Explosion & Fire Studio)
            if (exp_studio_.click_to_detonate && lmb_press && !rmb_short_click) {
                const Vec3 hit_pt = !hits.empty()
                    ? (ro + rd * std::max(hits[0].t, 0.25f))
                    : raycast_ground(mx, my);
                trigger_realistic_explosion(world, hit_pt);
            } else if (exp_studio_.click_to_ignite && lmb_press && !rmb_short_click) {
                const Vec3 hit_pt = !hits.empty()
                    ? (ro + rd * std::max(hits[0].t, 0.25f))
                    : raycast_ground(mx, my);
                spawn_volumetric_fire(hit_pt);
                toast(std::format("Ignited 3D Volumetric Fire ({} active)", exp_studio_.live_fires.size()));
            } else if (!hits.empty()) {
                // Smart Cycle-Through: single-clicking within 6px cycles overlapping objects; Double-Click focuses smoothly!
                const bool same_spot = lmb_press && !lmb_dbl && std::hypot(mx - last_pick_mx_, my - last_pick_my_) <= 6.0f;
                int chosen = hits[0].idx;
                if (same_spot && hits.size() > 1) {
                    for (usize k = 0; k < hits.size(); ++k) {
                        if (hits[k].idx == selected) {
                            chosen = hits[(k + 1) % hits.size()].idx;
                            break;
                        }
                    }
                }
                if (rmb_short_click) {
                    // Right-click on an unselected object selects it first; right-clicking an already-selected object keeps multi-select!
                    if (!is_entity_selected(chosen)) {
                        select_single(chosen);
                    } else {
                        selected = chosen;
                    }
                    inspect_sky = false;
                    inspect_camera = false;
                    inspector_tab = InspectorTab::Object;
                    show_ctx_menu_ = true;
                    ctx_menu_pos_ = {mx, my};
                    ctx_spawn_world_ = raycast_ground(mx, my);
                    ctx_opened_this_frame_ = true;
                    open_top_menu_ = -1;
                    open_vp_menu_ = -1;
                    show_play_menu_ = false;
                } else if (smart_link_picking_active_) {
                    smart_link_picking_active_ = false;
                    if (smart_link_sender_idx_ >= 0 && smart_link_sender_idx_ < static_cast<int>(entities.size()) &&
                        chosen != smart_link_sender_idx_) {
                        auto& tgt = entities[static_cast<usize>(chosen)];
                        const u64 tguid = ensure_entity_guid(tgt);
                        auto& snd = entities[static_cast<usize>(smart_link_sender_idx_)];
                        if (smart_link_pick_slot_ == 1) snd.smart->link_target_guid_2 = tguid;
                        else snd.smart->link_target_guid = tguid;
                        if (smart_link_pick_slot_ == 0) {
                            if (tgt.kind == EntityKind::PointLight) snd.smart->link_action = SmartLinkAction::ToggleLight;
                            else if (tgt.smart->role == SmartActorRole::InteractiveDoor) snd.smart->link_action = SmartLinkAction::UnlockAndOpen;
                            else if (tgt.smart->role == SmartActorRole::ExplosiveBarrel) snd.smart->link_action = SmartLinkAction::Detonate;
                            else if (tgt.smart->role == SmartActorRole::EnemyGuard) snd.smart->link_action = SmartLinkAction::SpawnAmbushAI;
                        }
                        select_single(smart_link_sender_idx_);
                        toast(std::format("Wired #{} {} -> {} ({})", smart_link_pick_slot_ + 1, snd.name, tgt.name,
                                          smart_link_action_label(snd.smart->link_action)));
                    }
                } else {
                    last_pick_mx_ = mx;
                    last_pick_my_ = my;
                    const bool shift_pick = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
                    if (ctrl || shift_pick) { // Shift+click / Ctrl+click: add or remove this object
                        toggle_multi_select(chosen);
                        toast(std::format("Selected {} object(s)", std::max<usize>(1u, multi_selected_.size())));
                    } else {
                        select_single(chosen);
                    }
                    inspect_sky = false;
                    inspect_camera = false;
                    inspector_tab = InspectorTab::Object;
                    if (lmb_dbl && !ctrl) {
                        focus_entity(chosen, &cam.position);
                    }
                }
            } else if (rmb_short_click) {
                show_ctx_menu_ = true;
                ctx_menu_pos_ = {mx, my};
                ctx_spawn_world_ = raycast_ground(mx, my);
                ctx_opened_this_frame_ = true;
                open_top_menu_ = -1;
                open_vp_menu_ = -1;
                show_play_menu_ = false;
            } else if (!ctrl && !(input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift))) {
                clear_multi_select();
                last_pick_mx_ = -1e5f;
                last_pick_my_ = -1e5f;
            }
        }

        // ---- 2b. BOX (MARQUEE) SELECTION: drag in the viewport. Shift = add, Ctrl = remove, plain = replace.
        if (vp_box_pending_) {
            if (active_gizmo_axis_ >= 0 || modal_transform_active_ || mesh_edit.active || dragging_prefab_ >= 0) {
                vp_box_pending_ = vp_box_active_ = false;
            } else if (lmb_down) {
                if (!vp_box_active_ && std::hypot(mx - vp_box_x0_, my - vp_box_y0_) > 6.0f * sc) vp_box_active_ = true;
                if (vp_box_active_) {
                    const f32 bx0 = std::clamp(std::min(vp_box_x0_, mx), m_x, m_x + m_w), bx1 = std::clamp(std::max(vp_box_x0_, mx), m_x, m_x + m_w);
                    const f32 by0 = std::clamp(std::min(vp_box_y0_, my), m_y, m_y + m_h), by1 = std::clamp(std::max(vp_box_y0_, my), m_y, m_y + m_h);
                    const Vec4 tint = vp_box_mode_ == 2 ? Vec4{1.0f, 0.42f, 0.38f, 1.0f} : Vec4{0.40f, 0.66f, 1.0f, 1.0f};
                    ui.rect(bx0, by0, bx1 - bx0, by1 - by0, Vec4{tint.x, tint.y, tint.z, 0.10f});
                    ui.rect(bx0, by0, bx1 - bx0, 1.0f * sc, tint);
                    ui.rect(bx0, by1 - 1.0f * sc, bx1 - bx0, 1.0f * sc, tint);
                    ui.rect(bx0, by0, 1.0f * sc, by1 - by0, tint);
                    ui.rect(bx1 - 1.0f * sc, by0, 1.0f * sc, by1 - by0, tint);
                }
            } else {
                if (vp_box_active_) {
                    const f32 bx0 = std::min(vp_box_x0_, mx), bx1 = std::max(vp_box_x0_, mx);
                    const f32 by0 = std::min(vp_box_y0_, my), by1 = std::max(vp_box_y0_, my);
                    if (vp_box_mode_ == 0) clear_multi_select();
                    int changed = 0;
                    for (usize i = 0; i < entities.size(); ++i) {
                        const auto& e = entities[i];
                        if (!e.visible || e.locked || (!clay_scene && e.is_static_village) || e.kind == EntityKind::Terrain) continue;
                        const bool is_ground = e.kind == EntityKind::Plane ||
                                               ((e.half_extents.y * std::abs(e.scale.y) < 0.35f) && (e.bounding_radius() > 10.0f));
                        if (is_ground) continue; // floors / backdrops would always be inside the box
                        Vec2 sp{};
                        if (!project_3d(e.world_center(), sp)) continue;
                        if (sp.x < bx0 || sp.x > bx1 || sp.y < by0 || sp.y > by1) continue;
                        const int idx = static_cast<int>(i);
                        if (vp_box_mode_ == 2) {
                            if (is_entity_selected(idx)) { toggle_multi_select(idx); ++changed; }
                        } else if (!is_entity_selected(idx)) {
                            if (selected >= 0 && multi_selected_.empty()) multi_selected_.insert(selected);
                            multi_selected_.insert(idx);
                            selected = idx;
                            ++changed;
                        }
                    }
                    if (selected >= 0) { inspect_sky = false; inspect_camera = false; inspector_tab = InspectorTab::Object; }
                    toast(std::format("Box select: {} object(s) selected", multi_selected_.size()));
                    (void)changed;
                }
                vp_box_pending_ = vp_box_active_ = false;
            }
        }

        // ---- 3. DRAG & DROP LIVE VIEWPORT GHOST + SPAWN ON RELEASE!
        if (dragging_prefab_ >= 0 && dragging_prefab_ < static_cast<int>(prefabs_.size())) {
            const auto& pf = prefabs_[static_cast<usize>(dragging_prefab_)];
            if (!over_left && !over_right && !over_top) {
                const Vec3 drop_pt = raycast_ground(mx, my);
                Vec2 pt_px{};
                if (project_3d(drop_pt, pt_px)) {
                    ui.circle_outline(pt_px.x, pt_px.y, 26.0f * sc, 2.5f * sc, {0.20f, 0.92f, 0.72f, 0.95f});
                    ui.circle_filled(pt_px.x, pt_px.y, 5.0f * sc, {0.20f, 0.92f, 0.72f, 1.0f});
                }
                if (lmb_rel) {
                    if (pf.kind == EntityKind::GridBox) {
                        spawn_grid_box(world, drop_pt, grid_box_studio_.cfg);
                        inspector_tab = InspectorTab::Object;
                        right_panel_open = true;
                        inspect_sky = false;
                        inspect_camera = false;
                        dragging_prefab_ = -1;
                    } else {
                        push_undo();
                        CraftEntity e;
                        e.kind = pf.kind;
                        e.name = std::format("{}_{:02d}", pf.label, static_cast<int>(entities.size()));
                        e.mesh = pf.mesh;
                        e.material = pf.material;
                        e.position = drop_pt + Vec3{0, pf.y_offset, 0};
                        e.scale = pf.default_scale;
                        e.local_center = pf.local_center;
                        e.half_extents = pf.half_extents;
                        e.pom_depth = pf.pom_depth;
                        e.casts_shadow = pf.casts_shadow;
                        e.has_collider = pf.has_collider;
                        e.world_lock_uv = true;
                        if (e.kind == EntityKind::PlayerPawn) {
                            for (auto& other : entities) {
                                if (other.kind == EntityKind::PlayerPawn) other.pawn->active_spawn = false;
                            }
                            e.pawn->active_spawn = true;
                        }
                        entities.push_back(std::move(e));
                        selected = static_cast<int>(entities.size()) - 1;
                        inspector_tab = InspectorTab::Object;
                        right_panel_open = true;
                        inspect_sky = false;
                        inspect_camera = false;
                        world.invalidate_contact_ao();
                        toast("Dropped " + pf.label + " into scene!");
                        dragging_prefab_ = -1;
                    }
                }
            } else if (lmb_rel) {
                dragging_prefab_ = -1;
            }
        }

        // Shared NOVA Studio 1.0 deep-navy palette (100/100 exact match to nova-studio.html).
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col_panel = theme.panel;
        const Vec4 col_card = theme.card;
        const Vec4 col_card_hi = theme.card_hover;
        const Vec4 col_border = theme.border;
        const Vec4 col_accent = theme.accent;
        const Vec4 col_green = theme.positive;
        const Vec4 col_amber = theme.warning;
        const Vec4 col_text = theme.text;
        const Vec4 col_muted = theme.muted_text;
        // NOVA Obsidian v2 tokens
        const Vec4 col_chrome = theme.chrome;
        const Vec4 col_well = theme.well;
        const Vec4 col_selected = theme.selected;
        const Vec4 col_border_hi = theme.border_strong;
        const Vec4 col_ink = theme.on_accent;
        const Vec4 col_danger = theme.danger;
        const Vec4 col_disabled = theme.text_disabled;
        const Vec4 col_row{1.0f, 1.0f, 1.0f, 0.025f}; // idle list row: barely-there zebra lift

        bool panel_input_blocked = false;
        // Shared Obsidian button: idle / hover / pressed / selected. Colour appears only when selected
        // (accent tint + 2px indicator) or as a faint hover edge, so the chrome stays calm and readable.
        auto btn = [&](f32 x, f32 y, f32 w, f32 h, std::string_view label, bool active, const Vec4& accent,
                       f32 fsz = 15.0f) -> bool {
            const bool hov = !panel_input_blocked && (mx >= x && mx <= x + w && my >= y && my <= y + h);
            const bool down = hov && lmb_down;
            const f32 rad = theme.radius_md * sc;
            Vec4 bg = down ? theme.card_pressed : (hov ? col_card_hi : col_card);
            Vec4 bd = hov ? Vec4{accent.x, accent.y, accent.z, 0.45f} : col_border;
            if (active) {
                bg = renderer::ui_tint(down ? theme.card_pressed : col_card, accent, hov ? 0.24f : 0.18f);
                bd = Vec4{accent.x, accent.y, accent.z, 0.80f};
            }
            ui.rect_rounded(x, y, w, h, rad, bg, bd, 1.0f * sc);
            if (active) ui.rect_rounded(x + 6.0f * sc, y + h - 3.0f * sc, w - 12.0f * sc, 2.0f * sc, 1.0f * sc, accent);
            const f32 draw_fsz = fsz * sc;
            const std::string fitted = renderer::ui_fit_label(ui, label, draw_fsz, std::max(8.0f, w - 12.0f * sc));
            const f32 tw = ui.measure_text(fitted, draw_fsz);
            ui.text(x + (w - tw) * 0.5f, y + (h - draw_fsz) * 0.5f + (down ? 0.5f * sc : 0.0f), fitted, draw_fsz,
                    (active || hov) ? col_text : Vec4{col_text.x, col_text.y, col_text.z, 0.92f});
            return hov && lmb_press;
        };

        // Solid call-to-action (PLAY, IMPORT, SHATTER): accent fill + AAA ink, soft lift shadow, 1px bevel.
        auto cta = [&](f32 x, f32 y, f32 w, f32 h, std::string_view label, const Vec4& fill, f32 fsz = 13.0f) -> bool {
            const bool hov = !panel_input_blocked && (mx >= x && mx <= x + w && my >= y && my <= y + h);
            const bool down = hov && lmb_down;
            const f32 rad = theme.radius_md * sc;
            if (!down) ui.rect_shadow(x, y + 1.5f * sc, w, h, rad, 7.0f * sc, renderer::ui_alpha(theme.shadow, 0.45f));
            const Vec4 bg = down ? fill : (hov ? renderer::ui_shade(fill, 0.14f) : fill);
            ui.rect_rounded(x, y, w, h, rad, bg);
            if (!down) ui.rect(x + rad, y + 1.0f * sc, w - 2.0f * rad, 1.0f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.22f});
            const f32 draw_fsz = fsz * sc;
            const std::string fitted = renderer::ui_fit_label(ui, label, draw_fsz, std::max(8.0f, w - 12.0f * sc));
            const f32 tw = ui.measure_text(fitted, draw_fsz);
            ui.text(x + (w - tw) * 0.5f, y + (h - draw_fsz) * 0.5f + (down ? 0.5f * sc : 0.0f), fitted, draw_fsz, col_ink);
            return hov && lmb_press;
        };

        auto slider = [&](u32 id, f32 x, f32 y, f32 w, f32 h, std::string_view label, f32& val,
                          f32 vmin, f32 vmax, const Vec4& bar_col, const char* fmt = "%.2f") -> bool {
            const bool hov = !panel_input_blocked && (mx >= x && mx <= x + w && my >= y && my <= y + h);
            bool changed = false;
            if (renderer::ui_slider_type_edit(ui, theme, sc, mx, my, panel_input_blocked, lmb_press,
                                              input.was_double_clicked(platform::MouseButton::Left),
                                              input.was_pressed(platform::MouseButton::Right), input,
                                              focused_text_id, active_slider_id_, slider_type_edit_, id,
                                              x, y, w, h, val, vmin, vmax, changed)) {
                if (changed) scene_dirty = true;
                return changed;
            }
            if (changed) scene_dirty = true;
            if (hov && lmb_press) {
                active_slider_id_ = id;
            }
            if (!panel_input_blocked && active_slider_id_ == id && lmb_down) {
                const f32 t = std::clamp((mx - x) / std::max(w, 1.0f), 0.0f, 1.0f);
                const f32 nv = vmin + (vmax - vmin) * t;
                if (std::abs(nv - val) > 1e-5f) {
                    val = nv;
                    changed = true;
                }
            }
            const f32 frac = std::clamp((val - vmin) / std::max(vmax - vmin, 1e-5f), 0.0f, 1.0f);
            {
                const bool drag = active_slider_id_ == id && lmb_down;
                const f32 rad = theme.radius_sm * sc;
                ui.rect_rounded(x, y, w, h, rad, col_well,
                                drag ? bar_col : (hov ? col_border_hi : col_border), 1.0f * sc);
                if (frac > 0.003f) {
                    const f32 fw = std::max(2.0f * sc, (w - 2.0f * sc) * frac);
                    ui.rect_rounded(x + 1.0f * sc, y + 1.0f * sc, fw, h - 2.0f * sc, std::max(0.0f, rad - 1.0f * sc),
                                    renderer::ui_tint(col_well, bar_col, drag ? 0.42f : (hov ? 0.34f : 0.28f)));
                    ui.rect(x + 1.0f * sc + fw - 2.0f * sc, y + 4.0f * sc, 2.0f * sc, h - 8.0f * sc, bar_col);
                }
            }
            char vbuf[32]{};
            std::snprintf(vbuf, sizeof(vbuf), fmt, val);
            f32 sfs = (w < 165.0f * sc) ? (12.5f * sc) : (14.0f * sc);
            const f32 spad = (w < 165.0f * sc) ? (7.0f * sc) : (9.0f * sc);
            const f32 lw0 = ui.measure_text(label, sfs);
            const f32 vw0 = ui.measure_text(vbuf, sfs);
            const f32 avail = std::max(12.0f, w - spad * 2.0f - 6.0f * sc);
            if (lw0 + vw0 > avail && (lw0 + vw0) > 1.0f) {
                sfs *= avail / (lw0 + vw0);
            }
            const f32 vw = ui.measure_text(vbuf, sfs);
            ui.text(x + spad, y + (h - sfs) * 0.5f, label, sfs, col_muted);
            ui.text(x + w - vw - spad, y + (h - sfs) * 0.5f, vbuf, sfs, col_text);
            if (changed && label != "VGEO Detail (px)" && label != "Camera Fly m/s") scene_dirty = true;
            return changed;
        };

        auto log_slider = [&](u32 id, f32 x, f32 y, f32 w, f32 h, std::string_view label, f32& val,
                              f32 vmin, f32 vmax, const Vec4& bar_col) -> bool {
            const f32 lo = std::log10(std::max(vmin, 1e-4f));
            const f32 hi = std::log10(std::max(vmax, vmin * 1.1f));
            f32 lv = std::log10(std::clamp(val, vmin, vmax));
            const bool hov = !panel_input_blocked && (mx >= x && mx <= x + w && my >= y && my <= y + h);
            bool changed = false;
            if (renderer::ui_slider_type_edit(ui, theme, sc, mx, my, panel_input_blocked, lmb_press,
                                              input.was_double_clicked(platform::MouseButton::Left),
                                              input.was_pressed(platform::MouseButton::Right), input,
                                              focused_text_id, active_slider_id_, slider_type_edit_, id,
                                              x, y, w, h, val, vmin, vmax, changed)) {
                return changed;
            }
            if (hov && lmb_press) active_slider_id_ = id;
            if (!panel_input_blocked && active_slider_id_ == id && lmb_down) {
                const f32 t = std::clamp((mx - x) / std::max(w, 1.0f), 0.0f, 1.0f);
                const f32 nv = std::pow(10.0f, lo + (hi - lo) * t);
                if (std::abs(nv - val) > 1e-5f * std::max(1.0f, val)) {
                    val = nv;
                    changed = true;
                }
                lv = lo + (hi - lo) * t;
            }
            const f32 frac = std::clamp((lv - lo) / std::max(hi - lo, 1e-5f), 0.0f, 1.0f);
            {
                const bool drag = active_slider_id_ == id && lmb_down;
                const f32 rad = theme.radius_sm * sc;
                ui.rect_rounded(x, y, w, h, rad, col_well,
                                drag ? bar_col : (hov ? col_border_hi : col_border), 1.0f * sc);
                if (frac > 0.003f) {
                    const f32 fw = std::max(2.0f * sc, (w - 2.0f * sc) * frac);
                    ui.rect_rounded(x + 1.0f * sc, y + 1.0f * sc, fw, h - 2.0f * sc, std::max(0.0f, rad - 1.0f * sc),
                                    renderer::ui_tint(col_well, bar_col, drag ? 0.42f : (hov ? 0.34f : 0.28f)));
                    ui.rect(x + 1.0f * sc + fw - 2.0f * sc, y + 4.0f * sc, 2.0f * sc, h - 8.0f * sc, bar_col);
                }
            }
            char vbuf[32]{};
            if (val >= 10.0f) std::snprintf(vbuf, sizeof(vbuf), "%.1f", val);
            else std::snprintf(vbuf, sizeof(vbuf), "%.2f", val);
            f32 sfs = 13.5f * sc;
            const f32 spad = 8.0f * sc;
            const f32 lw0 = ui.measure_text(label, sfs);
            const f32 vw0 = ui.measure_text(vbuf, sfs);
            const f32 avail = std::max(12.0f, w - spad * 2.0f - 6.0f * sc);
            if (lw0 + vw0 > avail && (lw0 + vw0) > 1.0f) {
                sfs *= avail / (lw0 + vw0);
            }
            const f32 vw = ui.measure_text(vbuf, sfs);
            ui.text(x + spad, y + (h - sfs) * 0.5f, label, sfs, col_muted);
            ui.text(x + w - vw - spad, y + (h - sfs) * 0.5f, vbuf, sfs, col_text);
            if (changed && label != "Camera Fly m/s") scene_dirty = true;
            return changed;
        };

        auto spawn_model_files = [&](const std::vector<std::filesystem::path>& files) {
            if (files.empty()) return;
            ensure_vfs_initialized();
            const Vec3 fwd = math::normalize(cam.target - cam.position);
            Vec3 sp = cam.position + fwd * 4.5f;
            if (clay_scene) {
                sp = {0.0f, 0.0f, 0.0f};
            } else {
                sp.y = ground_height_at(sp.x, sp.z) + 0.01f;
            }
            std::error_code ec;
            const auto vfs_root = std::filesystem::weakly_canonical(asset_vfs_.root(), ec);
            for (const auto& fp : files) {
                const auto fp_can = std::filesystem::weakly_canonical(fp, ec);
                const auto r_u8 = vfs_root.generic_u8string();
                const auto f_u8 = fp_can.generic_u8string();
                const bool inside_assets = !r_u8.empty() && !f_u8.empty() && f_u8.starts_with(r_u8);
                // Package external 3D models into Assets/ on the background worker thread -> ZERO UI freeze!
                enqueue_async_import(fp, sp, 0.0f, /*package_into_vfs=*/!inside_assets);
            }
            toast(std::format("Queued {} model(s) for async import!", files.size()));
        };

