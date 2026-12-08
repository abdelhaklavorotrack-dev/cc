            } else if (ent.kind == EntityKind::RigidEmitter) {
                // ---- NOVA KINETIC PARTICLE EMITTER & RIGID BODY ATTRIBUTE INSPECTOR ----
                const Vec4 em_cyan{0.18f, 0.92f, 1.00f, 1.0f};
                const Vec4 pro_indigo{0.44f, 0.52f, 1.00f, 1.0f};
                auto& ec = ent.emitter->cfg;
                const auto* live_em = find_rigid_emitter(ent.guid);
                const physics::RigidEmitterStats st = live_em ? live_em->stats() : physics::RigidEmitterStats{};
                const f32 g2 = 6.0f * sc;
                const f32 b2w = (iw - g2) * 0.5f;
                const f32 bh = 26.0f * sc;

                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy,
                        ent.emitter->pro_studio_mode ? "Particle Emitter Object [Dynamics]" : "Rigid Body Pour Emitter",
                        theme.font_body * sc, ent.emitter->pro_studio_mode ? pro_indigo : em_cyan);
                iy += 20 * sc;

                // Layout Switcher: Tabbed Pro Attributes vs Compact Single-Page Pour View
                if (btn(ix, iy, b2w, 22 * sc, "Pro Attributes", ent.emitter->pro_studio_mode, pro_indigo, theme.font_caption)) {
                    ent.emitter->pro_studio_mode = true;
                }
                if (btn(ix + b2w + g2, iy, b2w, 22 * sc, "Compact View", !ent.emitter->pro_studio_mode, em_cyan, theme.font_caption)) {
                    ent.emitter->pro_studio_mode = false;
                }
                iy += 27 * sc;

                // Live Telemetry Card (Frame clock, Active bodies, Follow Pos, Gravity, Visibility)
                const f32 cur_fr = live_em ? live_em->current_frame(30.0f) : 0.0f;
                ui.rect_rounded(ix, iy, iw, 44 * sc, 6 * sc, col_card, col_border, 1.0f);
                ui.text(ix + 10 * sc, iy + 5 * sc,
                        ent.emitter->pro_studio_mode
                            ? std::format("Frame {:.0f} / {} F  |  Active: {} / {}",
                                          cur_fr, ec.stop_frame > 0u ? std::to_string(ec.stop_frame) : std::string("Inf"),
                                          st.active_count, ec.max_active)
                            : std::format("Active: {} / {}  |  Awake: {}  |  Sleep: {}",
                                          st.active_count, ec.max_active, st.awake_count, st.sleeping_count),
                        theme.font_label * sc, col_text);
                ui.text(ix + 10 * sc, iy + 23 * sc,
                        ent.emitter->pro_studio_mode
                            ? std::format("Follow: {:.2f}  |  Grav: {:.0f} cm  |  Vis: {:.0f}%",
                                          ec.follow_position, ec.gravity_scale * -981.0f, ec.visibility * 100.0f)
                            : std::format("Source: {}  |  Spawned: {}  |  Seed: {}",
                                          ent.emitter->source_label, st.total_spawned, ec.seed),
                        theme.font_caption * sc, ent.emitter->pro_studio_mode ? pro_indigo : em_cyan);
                iy += 52 * sc;

                // Primary Live Transport & Actions
                if (btn(ix, iy, b2w, bh, ec.active ? "Emitting: LIVE" : "Emitting: PAUSED",
                        ec.active, ec.active ? col_green : col_amber, theme.font_label)) {
                    ec.active = !ec.active;
                    if (ec.active) physics_sim_in_editor_ = true;
                }
                if (btn(ix + b2w + g2, iy, b2w, bh, std::format("Burst +{}", ec.burst_count),
                        false, ent.emitter->pro_studio_mode ? pro_indigo : em_cyan, theme.font_label)) {
                    burst_rigid_emitter(selected, world);
                }
                iy += bh + 6 * sc;
                if (btn(ix, iy, b2w, bh, ent.emitter->pro_studio_mode ? "Restart (Frame 0)" : "Reset / Clear Pool",
                        false, col_danger, theme.font_label)) {
                    reset_rigid_emitter(selected);
                }
                if (btn(ix + b2w + g2, iy, b2w, bh, "Freeze to Scene", false, col_amber, theme.font_label)) {
                    freeze_rigid_emitter_to_scene(selected, world);
                }
                iy += bh + 10 * sc;

                if (ent.emitter->pro_studio_mode) {
                    // =========================================================================
                    // PRO 5-TAB ATTRIBUTE INSPECTOR (Particle | Emitter | Forces | Scene | Cache)
                    // =========================================================================
                    static constexpr const char* kProTabs[5] = {"Particle", "Emitter", "Forces", "Scene", "Cache"};
                    const f32 tg = 3.0f * sc;
                    const f32 tw = (iw - tg * 4.0f) * 0.20f;
                    for (u8 ti = 0u; ti < 5u; ++ti) {
                        if (btn(ix + (tw + tg) * static_cast<f32>(ti), iy, tw, 24 * sc,
                                kProTabs[ti], ent.emitter->pro_tab == ti, pro_indigo, theme.font_caption)) {
                            ent.emitter->pro_tab = ti;
                        }
                    }
                    iy += 30 * sc;

                    const f32 p3g = 4.0f * sc;
                    const f32 p3w = (iw - p3g * 2.0f) / 3.0f;

                    if (ent.emitter->pro_tab == 0u) {
                        // ---- TAB 0: PARTICLE ----
                        ui.text(ix, iy, "Particle Emission, Timing, Motion & Scale", theme.font_caption * sc, pro_indigo);
                        iy += 16 * sc;
                        if (slider(6770, ix, iy, iw, sh_row, "Birthrate", ec.rate, 0.0f, 200.0f, pro_indigo, "%.0f /s")) {}
                        iy += sh_row + 5 * sc;
                        {
                            f32 vis_pct = ec.visibility * 100.0f;
                            if (slider(6769, ix, iy, iw, sh_row, "Visibility", vis_pct, 0.0f, 100.0f, pro_indigo, "%.0f%%")) {
                                ec.visibility = std::clamp(vis_pct * 0.01f, 0.0f, 1.0f);
                            }
                            iy += sh_row + 5 * sc;
                            f32 sf = static_cast<f32>(ec.start_frame);
                            if (slider(6771, ix, iy, iw, sh_row, "Start Emission", sf, 0.0f, 300.0f, col_muted, "%.0f F")) {
                                ec.start_frame = static_cast<u32>(std::clamp(std::lround(sf), 0L, 300L));
                            }
                            iy += sh_row + 5 * sc;
                            f32 ef = static_cast<f32>(ec.stop_frame);
                            if (slider(6772, ix, iy, iw, sh_row, "Stop Emission (0=Inf)", ef, 0.0f, 900.0f, col_muted, "%.0f F")) {
                                ec.stop_frame = static_cast<u32>(std::clamp(std::lround(ef), 0L, 900L));
                            }
                            iy += sh_row + 5 * sc;
                            f32 sd = static_cast<f32>(ec.seed);
                            if (slider(6773, ix, iy, iw, sh_row, "Seed", sd, 0.0f, 9999.0f, col_muted, "%.0f")) {
                                ec.seed = static_cast<u32>(std::clamp(std::lround(sd), 0L, 9999L));
                            }
                            iy += sh_row + 6 * sc;
                            // Relative Speed & Tangential toggles
                            if (btn(ix, iy, b2w, 22 * sc, ec.relative_speed ? "Relative Speed: ON" : "Relative Speed: OFF",
                                    ec.relative_speed, pro_indigo, theme.font_caption)) {
                                ec.relative_speed = !ec.relative_speed;
                            }
                            if (btn(ix + b2w + g2, iy, b2w, 22 * sc, ec.tangential ? "Tangential: ON" : "Tangential: OFF",
                                    ec.tangential, em_cyan, theme.font_caption)) {
                                ec.tangential = !ec.tangential;
                            }
                            iy += 27 * sc;
                            f32 lf_fr = ec.lifetime * 30.0f;
                            if (slider(6774, ix, iy, iw, sh_row, "Lifetime (0=Inf)", lf_fr, 0.0f, 1800.0f, em_cyan, "%.0f F")) {
                                ec.lifetime = lf_fr / 30.0f;
                            }
                            iy += sh_row + 5 * sc;
                            f32 lvar_pct = ec.lifetime_variation * 100.0f;
                            if (slider(6775, ix, iy, iw, sh_row, "Lifetime Variation", lvar_pct, 0.0f, 95.0f, em_cyan, "%.0f%%")) {
                                ec.lifetime_variation = lvar_pct * 0.01f;
                            }
                            iy += sh_row + 5 * sc;
                            f32 spd_cm = ec.initial_speed * 100.0f;
                            if (slider(6776, ix, iy, iw, sh_row, "Speed", spd_cm, 0.0f, 800.0f, col_green, "%.0f cm")) {
                                ec.initial_speed = spd_cm * 0.01f;
                            }
                            iy += sh_row + 5 * sc;
                            f32 svar_pct = ec.speed_variation * 100.0f;
                            if (slider(6777, ix, iy, iw, sh_row, "Speed Variation", svar_pct, 0.0f, 95.0f, col_green, "%.0f%%")) {
                                ec.speed_variation = svar_pct * 0.01f;
                            }
                            iy += sh_row + 5 * sc;
                            f32 rot_deg = math::degrees(ec.angular_speed);
                            if (slider(6778, ix, iy, iw, sh_row, "Rotation", rot_deg, 0.0f, 720.0f, col_amber, "%.0f deg")) {
                                ec.angular_speed = math::radians(rot_deg);
                            }
                            iy += sh_row + 5 * sc;
                            f32 rvar_pct = ec.rotation_variation * 100.0f;
                            if (slider(6779, ix, iy, iw, sh_row, "Rotation Variation", rvar_pct, 0.0f, 100.0f, col_amber, "%.0f%%")) {
                                ec.rotation_variation = rvar_pct * 0.01f;
                            }
                            iy += sh_row + 5 * sc;
                            f32 base_sz = 0.5f * (ec.scale_min + ec.scale_max);
                            if (slider(6780, ix, iy, iw, sh_row, "Particle Size", base_sz, 0.06f, 1.20f, pro_indigo, "%.2f m")) {
                                ec.scale_min = std::max(0.04f, base_sz * 0.78f);
                                ec.scale_max = base_sz * 1.22f;
                            }
                            iy += sh_row + 5 * sc;
                            if (slider(6781, ix, iy, iw, sh_row, "End Scale", ec.end_scale, 0.10f, 4.00f, {1.00f, 0.44f, 0.82f, 1.0f}, "%.2fx")) {}
                            iy += sh_row + 5 * sc;
                            f32 esvar_pct = ec.end_scale_variation * 100.0f;
                            if (slider(6782, ix, iy, iw, sh_row, "End Scale Variation", esvar_pct, 0.0f, 95.0f, {1.00f, 0.44f, 0.82f, 1.0f}, "%.0f%%")) {
                                ec.end_scale_variation = esvar_pct * 0.01f;
                            }
                            iy += sh_row + 5 * sc;
                        }
                    } else if (ent.emitter->pro_tab == 1u) {
                        // ---- TAB 1: EMITTER ----
                        ui.text(ix, iy, "Emitter Type & Aperture Dimensions", theme.font_caption * sc, pro_indigo);
                        iy += 16 * sc;
                        if (btn(ix, iy, b2w, 24 * sc, "Pyramid", ec.shape == physics::EmitterShape::Pyramid, pro_indigo, theme.font_caption)) {
                            ec.shape = physics::EmitterShape::Pyramid;
                        }
                        if (btn(ix + b2w + g2, iy, b2w, 24 * sc, "Cone", ec.shape == physics::EmitterShape::Cone, pro_indigo, theme.font_caption)) {
                            ec.shape = physics::EmitterShape::Cone;
                        }
                        iy += 28 * sc;
                        static constexpr physics::EmitterShape kExtraShapes[4] = {
                            physics::EmitterShape::Box, physics::EmitterShape::Sphere,
                            physics::EmitterShape::Ring, physics::EmitterShape::MeshSurface,
                        };
                        const f32 p4g = 4.0f * sc;
                        const f32 p4w = (iw - p4g * 3.0f) * 0.25f;
                        for (int si = 0; si < 4; ++si) {
                            if (btn(ix + (p4w + p4g) * static_cast<f32>(si), iy, p4w, 21 * sc,
                                    physics::emitter_shape_name(kExtraShapes[si]), ec.shape == kExtraShapes[si], em_cyan, theme.font_caption)) {
                                ec.shape = kExtraShapes[si];
                            }
                        }
                        iy += 27 * sc;
                        if (ec.shape == physics::EmitterShape::MeshSurface) {
                            const usize sp_cnt = live_em ? live_em->surface_point_count() : 0u;
                            const bool sp_pick = (eyedropper_mode_ == EyedropperMode::EmitterSurfaceMesh && eyedropper_owner_idx_ == selected);
                            const std::string sp_lbl = sp_pick
                                ? std::string("    Picking Surface... (Click Object)")
                                : (sp_cnt > 0u ? std::format("    Pick Surface ({}, {} pts)", ent.emitter->surface_source_label, sp_cnt)
                                               : std::string("    Pick Surface Mesh (Eyedropper)"));
                            if (btn(ix, iy, iw, 24 * sc, sp_lbl, sp_pick || sp_cnt > 0u, sp_pick ? Vec4{0.22f, 0.96f, 0.90f, 1.0f} : col_green, theme.font_caption)) {
                                start_eyedropper(EyedropperMode::EmitterSurfaceMesh, selected,
                                                 "Eyedropper ON: Click any Mesh in Viewport or Outliner to bind as Emitter Surface!");
                            }
                            draw_eyedropper_icon(ui, ix + 15.0f * sc, iy + 12.0f * sc, 13.0f * sc,
                                                 sp_pick ? Vec4{0.05f, 0.12f, 0.14f, 1.0f} : Vec4{0.22f, 0.96f, 0.90f, 1.0f});
                            iy += 29 * sc;
                        }
                        {
                            f32 x_cm = ec.shape_extents.x * 200.0f;
                            if (slider(6783, ix, iy, iw, sh_row, "X-Size", x_cm, 4.0f, 600.0f, pro_indigo, "%.0f cm")) {
                                ec.shape_extents.x = x_cm * 0.005f;
                                ent.half_extents.x = std::max(0.15f, ec.shape_extents.x);
                            }
                            iy += sh_row + 5 * sc;
                            f32 y_cm = ec.shape_extents.z * 200.0f;
                            if (slider(6784, ix, iy, iw, sh_row, "Y-Size", y_cm, 4.0f, 600.0f, pro_indigo, "%.0f cm")) {
                                ec.shape_extents.z = y_cm * 0.005f;
                                ent.half_extents.z = std::max(0.15f, ec.shape_extents.z);
                            }
                            iy += sh_row + 5 * sc;
                            if (slider(6785, ix, iy, iw, sh_row, "Angle Horizontal", ec.angle_horizontal_deg, 0.0f, 180.0f, em_cyan, "%.0f deg")) {}
                            iy += sh_row + 5 * sc;
                            if (slider(6786, ix, iy, iw, sh_row, "Angle Vertical",   ec.angle_vertical_deg,   0.0f, 180.0f, em_cyan, "%.0f deg")) {}
                            iy += sh_row + 10 * sc;
                        }
                        // Emitted Child Geometry & PBR Palette
                        ui.text(ix, iy, "Emitted Child Geometry & PBR Palette", theme.font_caption * sc, col_muted);
                        iy += 16 * sc;
                        if (btn(ix, iy, b2w, 22 * sc, ent.emitter->multi_mesh_mode ? "Multi-Mesh Pool: ON" : "Multi-Mesh Pool: OFF",
                                ent.emitter->multi_mesh_mode, em_cyan, theme.font_caption)) {
                            ent.emitter->multi_mesh_mode = !ent.emitter->multi_mesh_mode;
                            sync_emitter_variant_specs(ent);
                        }
                        if (btn(ix + b2w + g2, iy, b2w, 22 * sc, ent.emitter->color_variation ? "Color Palette: ON" : "Color Palette: OFF",
                                ent.emitter->color_variation, {0.96f, 0.56f, 0.24f, 1.0f}, theme.font_caption)) {
                            ent.emitter->color_variation = !ent.emitter->color_variation;
                            if (ent.emitter->color_variation) ensure_rigid_emitter_palettes(world);
                        }
                        iy += 26 * sc;
                        if (ent.emitter->color_variation) {
                            static constexpr const char* kPalNames[4] = {"Pastels", "Jewels", "Metals", "Industrial"};
                            for (u8 pi = 0; pi < 4u; ++pi) {
                                if (btn(ix + (p4w + p4g) * static_cast<f32>(pi), iy, p4w, 20 * sc,
                                        kPalNames[pi], ent.emitter->color_palette == pi, {0.96f, 0.56f, 0.24f, 1.0f}, theme.font_caption)) {
                                    ent.emitter->color_palette = pi;
                                    ensure_rigid_emitter_palettes(world);
                                }
                            }
                            iy += 25 * sc;
                        }
                        const char* kEmitMeshes[6] = {
                            "Cube", "Sphere", "Cylinder", "Cone", "Torus",
                            ent.emitter->custom_slot_label.empty() ? "Crate" : ent.emitter->custom_slot_label.c_str()
                        };
                        for (u8 mi = 0; mi < 6; ++mi) {
                            const f32 mxp = ix + static_cast<f32>(mi % 3) * (p3w + p3g);
                            const f32 myp = iy + static_cast<f32>(mi / 3) * (22 * sc + 4 * sc);
                            if (ent.emitter->multi_mesh_mode) {
                                const u8 wv = ent.emitter->multi_weights[mi];
                                const std::string lbl = (wv > 0u) ? std::format("{} ({})", kEmitMeshes[mi], wv) : std::string(kEmitMeshes[mi]);
                                if (btn(mxp, myp, p3w, 22 * sc, lbl, wv > 0u, pro_indigo, theme.font_caption)) {
                                    ent.emitter->multi_weights[mi] = (wv == 0u) ? 10u : (wv == 10u ? 20u : (wv == 20u ? 5u : 0u));
                                    sync_emitter_variant_specs(ent);
                                }
                            } else {
                                if (btn(mxp, myp, p3w, 22 * sc, kEmitMeshes[mi], ent.emitter->mesh_preset == mi, pro_indigo, theme.font_caption)) {
                                    ent.emitter->mesh_preset = mi;
                                    (void)resolve_emitter_mesh(ent, world);
                                }
                            }
                        }
                        iy += (22 * sc + 4 * sc) * 2.0f + 4 * sc;
                        {
                            const bool src_pick = (eyedropper_mode_ == EyedropperMode::EmitterSourceMesh && eyedropper_owner_idx_ == selected);
                            if (btn(ix, iy, b2w, 24 * sc, src_pick ? "    Click Mesh..." : "    Pick Source Mesh",
                                    src_pick || (ent.emitter->mesh_preset == 6u && !ent.emitter->multi_mesh_mode),
                                    src_pick ? Vec4{0.22f, 0.96f, 0.90f, 1.0f} : col_accent, theme.font_caption)) {
                                start_eyedropper(EyedropperMode::EmitterSourceMesh, selected,
                                                 "Eyedropper ON: Click any Mesh / GLB in Viewport or Outliner to emit it!");
                            }
                            draw_eyedropper_icon(ui, ix + 14.0f * sc, iy + 12.0f * sc, 12.5f * sc,
                                                 src_pick ? Vec4{0.05f, 0.12f, 0.14f, 1.0f} : Vec4{0.22f, 0.96f, 0.90f, 1.0f});
                        }
                        if (btn(ix + b2w + g2, iy, b2w, 24 * sc, "Bind GLB -> Slot 6", ent.emitter->custom_slot_mesh.id != 0u, em_cyan, theme.font_caption)) {
                            (void)bind_custom_mesh_slot_to_emitter(selected);
                        }
                        iy += 29 * sc;
                    } else if (ent.emitter->pro_tab == 2u) {
                        // ---- TAB 2: RIGID BODY -> FORCES & DYNAMICS ----
                        ui.text(ix, iy, "Rigid Body Forces (Follow Position / Rotation)", theme.font_caption * sc, pro_indigo);
                        iy += 16 * sc;
                        if (slider(6787, ix, iy, iw, sh_row, "Follow Position", ec.follow_position, 0.0f, 5.0f, pro_indigo, "%.2f")) {
                            rigid_world_.wake_all();
                        }
                        iy += sh_row + 5 * sc;
                        if (slider(6788, ix, iy, iw, sh_row, "Follow Rotation", ec.follow_rotation, 0.0f, 5.0f, em_cyan,  "%.2f")) {
                            rigid_world_.wake_all();
                        }
                        iy += sh_row + 5 * sc;
                        if (slider(6789, ix, iy, iw, sh_row, "Linear Damping",  ec.follow_damping,  0.1f, 8.0f, col_muted, "%.2f")) {}
                        iy += sh_row + 8 * sc;

                        // Mode (Exclude / Include) + Interactive Force Objects List with Eyedropper!
                        ui.text(ix, iy, "Force Objects Mode (Exclude / Include)", theme.font_caption * sc, col_muted);
                        iy += 16 * sc;
                        if (btn(ix, iy, b2w, 22 * sc, "Exclude", !ec.force_include_mode, col_amber, theme.font_caption)) {
                            ec.force_include_mode = false;
                            rigid_world_.wake_all();
                        }
                        if (btn(ix + b2w + g2, iy, b2w, 22 * sc, "Include (Follow Target)", ec.force_include_mode, pro_indigo, theme.font_caption)) {
                            ec.force_include_mode = true;
                            rigid_world_.wake_all();
                        }
                        iy += 26 * sc;
                        {
                            const bool fobj_pick = (eyedropper_mode_ == EyedropperMode::EmitterForceObject && eyedropper_owner_idx_ == selected);
                            const f32 clr_w = ent.emitter->force_object_guids.empty() ? 0.0f : 56.0f * sc;
                            const f32 pk_w = iw - (clr_w > 0.0f ? (clr_w + 4.0f * sc) : 0.0f);
                            if (btn(ix, iy, pk_w, 24 * sc,
                                    fobj_pick ? "    Click Object in Viewport/Outliner..." : "    Pick Object into Force List",
                                    fobj_pick, fobj_pick ? Vec4{0.22f, 0.96f, 0.90f, 1.0f} : pro_indigo, theme.font_caption)) {
                                start_eyedropper(EyedropperMode::EmitterForceObject, selected,
                                                 "Eyedropper ON: Click any Scene Object to add to Forces Object List!");
                            }
                            draw_eyedropper_icon(ui, ix + 14.0f * sc, iy + 12.0f * sc, 12.5f * sc,
                                                 fobj_pick ? Vec4{0.05f, 0.12f, 0.14f, 1.0f} : Vec4{0.22f, 0.96f, 0.90f, 1.0f});
                            if (clr_w > 0.0f) {
                                if (btn(ix + pk_w + 4.0f * sc, iy, clr_w, 24 * sc, "Clear", false, col_danger, theme.font_caption)) {
                                    ent.emitter->force_object_guids.clear();
                                    rigid_world_.wake_all();
                                }
                            }
                            iy += 28 * sc;

                            // Interactive Objects List Box
                            const usize n_obj = ent.emitter->force_object_guids.size();
                            const f32 box_h = std::max(34.0f * sc, static_cast<f32>(n_obj) * 22.0f * sc + 10.0f * sc);
                            ui.rect_rounded(ix, iy, iw, box_h, 5.0f * sc, col_well, col_border, 1.0f);
                            if (n_obj == 0u) {
                                ui.text(ix + 10.0f * sc, iy + 10.0f * sc,
                                        ec.force_include_mode ? "No targets (using Emitter center)" : "Empty (all particles follow Emitter)",
                                        theme.font_caption * sc, col_muted);
                            } else {
                                f32 oy = iy + 5.0f * sc;
                                for (usize oi = 0u; oi < ent.emitter->force_object_guids.size(); ) {
                                    const u64 og = ent.emitter->force_object_guids[oi];
                                    std::string oname = std::format("Object #{:X}", og & 0xFFFFu);
                                    for (const auto& eo : entities) {
                                        if (eo.guid == og) { oname = eo.name; break; }
                                    }
                                    ui.circle_filled(ix + 11.0f * sc, oy + 9.0f * sc, 3.0f * sc, ec.force_include_mode ? em_cyan : col_amber, 8);
                                    ui.text(ix + 20.0f * sc, oy + 3.0f * sc,
                                            renderer::ui_fit_label(ui, oname, theme.font_caption * sc, iw - 54.0f * sc),
                                            theme.font_caption * sc, col_text);
                                    if (btn(ix + iw - 24.0f * sc, oy, 19.0f * sc, 18.0f * sc, "x", false, col_danger, theme.font_caption)) {
                                        ent.emitter->force_object_guids.erase(ent.emitter->force_object_guids.begin() + static_cast<std::ptrdiff_t>(oi));
                                        continue;
                                    }
                                    oy += 22.0f * sc;
                                    ++oi;
                                }
                            }
                            iy += box_h + 8 * sc;
                        }

                        // Rigid Body Mass & Collision Dynamics
                        ui.text(ix, iy, "Rigid Body Dynamics & Collision", theme.font_caption * sc, col_muted);
                        iy += 16 * sc;
                        if (slider(6796, ix, iy, iw, sh_row, "Mass Scale", ec.mass_scale, 0.10f, 10.0f, col_muted, "%.2fx")) {}
                        iy += sh_row + 5 * sc;
                        if (slider(6793, ix, iy, iw, sh_row, "Bounce",     ec.restitution, 0.0f, 1.0f, col_amber, "%.2f")) {}
                        iy += sh_row + 5 * sc;
                        if (slider(6794, ix, iy, iw, sh_row, "Friction",   ec.friction,    0.0f, 1.5f, col_muted, "%.2f")) {}
                        iy += sh_row + 7 * sc;
                        if (btn(ix, iy, b2w, 22 * sc, ec.stick_on_impact ? "Stick Impact: ON" : "Stick Impact: OFF",
                                ec.stick_on_impact, {0.96f, 0.44f, 0.24f, 1.0f}, theme.font_caption)) {
                            ec.stick_on_impact = !ec.stick_on_impact;
                        }
                        if (btn(ix + b2w + g2, iy, b2w, 22 * sc, ec.emit_impact_events ? "Impact Sparks: ON" : "Impact Sparks: OFF",
                                ec.emit_impact_events, col_amber, theme.font_caption)) {
                            ec.emit_impact_events = !ec.emit_impact_events;
                        }
                        iy += 28 * sc;

                        // Instant 1-Click Kinetic Simulation Recipes
                        ui.text(ix, iy, "Kinetic Simulation Presets", theme.font_caption * sc, {1.00f, 0.44f, 0.82f, 1.0f});
                        iy += 16 * sc;
                        if (cta(ix, iy, iw, 26 * sc, "Zero-G Kinetic Cluster (Follow 0.4 + 0 cm)", pro_indigo, theme.font_caption)) {
                            ec.shape = physics::EmitterShape::Pyramid;
                            ec.shape_extents = {0.10f, 0.10f, 0.10f};
                            ec.rate = 25.0f;
                            ec.visibility = 1.0f;
                            ec.start_frame = 0u;
                            ec.stop_frame = 300u;
                            ec.lifetime = 20.0f;
                            ec.initial_speed = 1.50f;
                            ec.angular_speed = 6.283185f;
                            ec.rotation_variation = 1.0f;
                            ec.end_scale = 1.0f;
                            ec.end_scale_variation = 0.30f;
                            ec.follow_position = 0.40f;
                            ec.follow_rotation = 0.0f;
                            ec.follow_damping = 1.4f;
                            ec.gravity_scale = 0.0f;
                            ec.high_density_solver = true;
                            ec.field_type = physics::EmitterFieldType::None;
                            physics_sim_in_editor_ = true;
                            rigid_world_.wake_all();
                            toast("Applied Zero-G Kinetic Cluster Preset (Follow 0.4, Gravity 0 cm, Birthrate 25)!");
                        }
                        iy += 31 * sc;
                        if (cta(ix, iy, iw, 26 * sc, "Inflating Core Cluster (End Scale 2.2x)", {1.00f, 0.44f, 0.82f, 1.0f}, theme.font_caption)) {
                            ec.shape = physics::EmitterShape::Sphere;
                            ec.shape_extents = {0.55f, 0.55f, 0.55f};
                            ec.rate = 28.0f;
                            ec.initial_speed = 0.80f;
                            ec.scale_min = 0.12f;
                            ec.scale_max = 0.20f;
                            ec.end_scale = 2.20f;
                            ec.end_scale_variation = 0.35f;
                            ec.follow_position = 0.65f;
                            ec.follow_damping = 2.2f;
                            ec.gravity_scale = 0.0f;
                            ec.high_density_solver = true;
                            ec.field_type = physics::EmitterFieldType::GrowingClusters;
                            ec.cluster_zero_g = true;
                            physics_sim_in_editor_ = true;
                            rigid_world_.wake_all();
                            toast("Inflating Core Cluster ACTIVE — particles grow 2.2x into a tight zero-G cluster!");
                        }
                        iy += 32 * sc;

                        ui.text(ix, iy, "Optional Secondary Field (Vortex / Flock / Grow)", theme.font_caption * sc, col_muted);
                        iy += 16 * sc;
                        for (int fi = 0; fi < 8; ++fi) {
                            const auto ft = static_cast<physics::EmitterFieldType>(fi);
                            const f32 p4g = 4.0f * sc;
                            const f32 p4w = (iw - p4g * 3.0f) * 0.25f;
                            const f32 fx = ix + static_cast<f32>(fi % 4) * (p4w + p4g);
                            const f32 fy = iy + static_cast<f32>(fi / 4) * (22 * sc + 4 * sc);
                            if (btn(fx, fy, p4w, 22 * sc, physics::emitter_field_name(ft),
                                    ec.field_type == ft, {1.00f, 0.44f, 0.82f, 1.0f}, theme.font_caption)) {
                                ec.field_type = ft;
                                rigid_world_.wake_all();
                            }
                        }
                        iy += (22 * sc + 4 * sc) * 2.0f + 4 * sc;
                    } else if (ent.emitter->pro_tab == 3u) {
                        // ---- TAB 3: SIMULATION -> SCENE ----
                        ui.text(ix, iy, "Simulation Scene (Solver, Gravity, Scale & Range)", theme.font_caption * sc, pro_indigo);
                        iy += 16 * sc;
                        if (btn(ix, iy, b2w, 23 * sc, "Solver: High-Density", ec.high_density_solver, pro_indigo, theme.font_caption)) {
                            ec.high_density_solver = true;
                            rigid_world_.wake_all();
                        }
                        if (btn(ix + b2w + g2, iy, b2w, 23 * sc, "Solver: Standard", !ec.high_density_solver, col_muted, theme.font_caption)) {
                            ec.high_density_solver = false;
                        }
                        iy += 28 * sc;
                        {
                            f32 grav_cm = ec.gravity_scale * -981.0f;
                            if (slider(6790, ix, iy, iw, sh_row, "Gravity", grav_cm, -2000.0f, 1000.0f, col_green, "%.0f cm")) {
                                ec.gravity_scale = grav_cm / -981.0f;
                                rigid_world_.wake_all();
                            }
                            iy += sh_row + 5 * sc;
                            if (btn(ix, iy, p3w, 22 * sc, "0 cm (Zero-G)", std::abs(ec.gravity_scale) < 0.01f, col_green, theme.font_caption)) {
                                ec.gravity_scale = 0.0f;
                                rigid_world_.wake_all();
                                toast("Gravity set to 0 cm (Zero-G)");
                            }
                            if (btn(ix + p3w + p3g, iy, p3w, 22 * sc, "-981 cm Earth", std::abs(ec.gravity_scale - 1.0f) < 0.05f, col_amber, theme.font_caption)) {
                                ec.gravity_scale = 1.0f;
                                rigid_world_.wake_all();
                            }
                            if (btn(ix + (p3w + p3g) * 2.0f, iy, p3w, 22 * sc, "+200 cm Float", ec.gravity_scale < -0.10f, em_cyan, theme.font_caption)) {
                                ec.gravity_scale = -200.0f / 981.0f;
                                rigid_world_.wake_all();
                            }
                            iy += 27 * sc;
                            if (slider(6791, ix, iy, iw, sh_row, "Time Scale", ec.time_scale, 0.05f, 2.50f, pro_indigo, "%.2fx")) {}
                            iy += sh_row + 5 * sc;
                            f32 sc_cm = ec.scene_scale * 100.0f;
                            if (slider(6797, ix, iy, iw, sh_row, "Scene Scale", sc_cm, 10.0f, 500.0f, em_cyan, "%.0f cm")) {
                                ec.scene_scale = std::clamp(sc_cm * 0.01f, 0.10f, 5.0f);
                            }
                            iy += sh_row + 6 * sc;
                            if (btn(ix, iy, iw, 22 * sc,
                                    ec.simulate_before_generators ? "Simulate Before Generators: ON" : "Simulate Before Generators: OFF",
                                    ec.simulate_before_generators, pro_indigo, theme.font_caption)) {
                                ec.simulate_before_generators = !ec.simulate_before_generators;
                            }
                            iy += 27 * sc;
                            if (btn(ix, iy, b2w, 22 * sc, ec.loop_frame_range ? "Project Frame Range: ON" : "Project Frame Range: OFF",
                                    ec.loop_frame_range, pro_indigo, theme.font_caption)) {
                                ec.loop_frame_range = !ec.loop_frame_range;
                            }
                            if (btn(ix + b2w + g2, iy, b2w, 22 * sc, ec.overlap_free_spawn ? "No-Overlap: ON" : "No-Overlap: OFF",
                                    ec.overlap_free_spawn, col_green, theme.font_caption)) {
                                ec.overlap_free_spawn = !ec.overlap_free_spawn;
                            }
                            iy += 27 * sc;
                            if (ec.loop_frame_range) {
                                f32 psf = static_cast<f32>(ec.project_start_frame);
                                if (slider(6798, ix, iy, iw, sh_row, "Start Frame", psf, 0.0f, 300.0f, col_muted, "%.0f F")) {
                                    ec.project_start_frame = static_cast<u32>(std::clamp(std::lround(psf), 0L, 300L));
                                }
                                iy += sh_row + 5 * sc;
                                f32 pef = static_cast<f32>(ec.project_end_frame);
                                if (slider(6799, ix, iy, iw, sh_row, "End Frame", pef, 10.0f, 900.0f, col_muted, "%.0f F")) {
                                    ec.project_end_frame = static_cast<u32>(std::clamp(std::lround(pef), 10L, 900L));
                                }
                                iy += sh_row + 5 * sc;
                            }
                            f32 max_f = static_cast<f32>(ec.max_active);
                            if (slider(6792, ix, iy, iw, sh_row, "Max Bodies", max_f, 20.0f, 2500.0f, em_cyan, "%.0f")) {
                                ec.max_active = static_cast<u32>(std::clamp(std::lround(max_f), 20L, 2500L));
                            }
                            iy += sh_row + 7 * sc;
                        }
                    } else {
                        // ---- TAB 4: CACHE & PHYSICS BRUSH ----
                        auto& em_ref = get_or_create_rigid_emitter(ent);
                        const u32 c_frames = em_ref.cached_frame_count();
                        const f32 c_mb = static_cast<f32>(em_ref.cache_memory_bytes()) / (1024.0f * 1024.0f);
                        ui.text(ix, iy, std::format("Simulation Cache ({} / {} fr | {:.2f} MB)", c_frames, em_ref.max_cache_frames(), c_mb),
                                theme.font_caption * sc, col_amber);
                        iy += 16 * sc;
                        const bool rec = em_ref.is_recording();
                        const bool pb = em_ref.is_playback();
                        if (btn(ix, iy, p3w, 23 * sc, rec ? "Stop Rec" : "Bake Cache", rec, col_danger, theme.font_caption)) {
                            if (rec) em_ref.stop_recording();
                            else { em_ref.start_recording(360u); ec.active = true; physics_sim_in_editor_ = true; }
                        }
                        if (btn(ix + p3w + p3g, iy, p3w, 23 * sc, pb ? "Live Sim" : "Scrub Mode", pb, col_amber, theme.font_caption)) {
                            if (c_frames > 0u) { em_ref.set_playback(!pb); ent.emitter->cache_autoplay = false; }
                            else toast("Click 'Bake Cache' first!");
                        }
                        if (btn(ix + (p3w + p3g) * 2.0f, iy, p3w, 23 * sc, "Clear", false, col_muted, theme.font_caption)) {
                            em_ref.clear_cache();
                            ent.emitter->cache_autoplay = false;
                        }
                        iy += 28 * sc;
                        if (btn(ix, iy, b2w, 22 * sc, "Save .novasim", false, em_cyan, theme.font_caption)) {
                            (void)save_emitter_cache_dialog(selected);
                        }
                        if (btn(ix + b2w + g2, iy, b2w, 22 * sc, "Load .novasim", !ent.emitter->cache_file_path.empty(), col_accent, theme.font_caption)) {
                            (void)load_emitter_cache_dialog(selected);
                        }
                        iy += 28 * sc;
                        if (c_frames > 0u && pb) {
                            f32 fr_f = static_cast<f32>(em_ref.playback_frame());
                            if (slider(6795, ix, iy, iw, sh_row, "Scrub Frame", fr_f, 0.0f, static_cast<f32>(c_frames - 1u), col_amber, "%.0f")) {
                                em_ref.set_playback_frame(static_cast<u32>(std::clamp(std::lround(fr_f), 0L, static_cast<long>(c_frames - 1u))));
                                ent.emitter->cache_autoplay = false;
                            }
                            iy += sh_row + 6 * sc;
                        }
                        if (cta(ix, iy, iw, 26 * sc,
                                ent.emitter->brush_mode ? "Physics Pour Brush: ACTIVE (Esc Exit)" : "Enable Physics Pour Brush",
                                ent.emitter->brush_mode ? col_green : col_accent, theme.font_caption)) {
                            ent.emitter->brush_mode = !ent.emitter->brush_mode;
                            if (ent.emitter->brush_mode) { ec.active = false; physics_sim_in_editor_ = true; }
                        }
                        iy += 31 * sc;
                    }
                } else {
                // Source Mesh Presets + Multi-Mesh Weighted Pool + Custom Scene Mesh Picker
                ui.text(ix, iy, "Source Asset & Multi-Mesh Pool", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                if (btn(ix, iy, b2w, 23 * sc, ent.emitter->multi_mesh_mode ? "Multi-Mesh Pool: ON" : "Multi-Mesh Pool: OFF",
                        ent.emitter->multi_mesh_mode, em_cyan, theme.font_caption)) {
                    ent.emitter->multi_mesh_mode = !ent.emitter->multi_mesh_mode;
                    sync_emitter_variant_specs(ent);
                }
                if (btn(ix + b2w + g2, iy, b2w, 23 * sc, ent.emitter->color_variation ? "Color Palette: ON" : "Color Palette: OFF",
                        ent.emitter->color_variation, {0.96f, 0.56f, 0.24f, 1.0f}, theme.font_caption)) {
                    ent.emitter->color_variation = !ent.emitter->color_variation;
                    if (ent.emitter->color_variation) ensure_rigid_emitter_palettes(world);
                }
                iy += 27 * sc;

                if (ent.emitter->color_variation) {
                    const f32 p4g = 4.0f * sc;
                    const f32 p4w = (iw - p4g * 3.0f) * 0.25f;
                    static constexpr const char* kPalNames[4] = {"Pastels", "Jewels", "Metals", "Industrial"};
                    for (u8 pi = 0; pi < 4u; ++pi) {
                        if (btn(ix + (p4w + p4g) * static_cast<f32>(pi), iy, p4w, 21 * sc,
                                kPalNames[pi], ent.emitter->color_palette == pi, {0.96f, 0.56f, 0.24f, 1.0f}, theme.font_caption)) {
                            ent.emitter->color_palette = pi;
                            ensure_rigid_emitter_palettes(world);
                        }
                    }
                    iy += 26 * sc;
                }

                const f32 p3g = 4.0f * sc;
                const f32 p3w = (iw - p3g * 2.0f) / 3.0f;
                const char* kEmitMeshes[6] = {
                    "Cube", "Sphere", "Cylinder", "Cone", "Torus",
                    ent.emitter->custom_slot_label.empty() ? "Crate" : ent.emitter->custom_slot_label.c_str()
                };
                for (u8 mi = 0; mi < 6; ++mi) {
                    const f32 mxp = ix + static_cast<f32>(mi % 3) * (p3w + p3g);
                    const f32 myp = iy + static_cast<f32>(mi / 3) * (23 * sc + 4 * sc);
                    if (ent.emitter->multi_mesh_mode) {
                        const u8 wv = ent.emitter->multi_weights[mi];
                        const std::string lbl = (wv > 0u) ? std::format("{} ({})", kEmitMeshes[mi], wv) : std::string(kEmitMeshes[mi]);
                        if (btn(mxp, myp, p3w, 23 * sc, lbl, wv > 0u, em_cyan, theme.font_caption)) {
                            ent.emitter->multi_weights[mi] = (wv == 0u) ? 10u : (wv == 10u ? 20u : (wv == 20u ? 5u : 0u));
                            sync_emitter_variant_specs(ent);
                        }
                    } else {
                        if (btn(mxp, myp, p3w, 23 * sc, kEmitMeshes[mi], ent.emitter->mesh_preset == mi, em_cyan, theme.font_caption)) {
                            ent.emitter->mesh_preset = mi;
                            (void)resolve_emitter_mesh(ent, world);
                        }
                    }
                }
                iy += (23 * sc + 4 * sc) * 2.0f + 2 * sc;
                {
                    const bool src_pick = (eyedropper_mode_ == EyedropperMode::EmitterSourceMesh && eyedropper_owner_idx_ == selected);
                    if (btn(ix, iy, b2w, 24 * sc, src_pick ? "    Click Mesh..." : "    Pick Source Mesh",
                            src_pick || (ent.emitter->mesh_preset == 6u && !ent.emitter->multi_mesh_mode),
                            src_pick ? Vec4{0.22f, 0.96f, 0.90f, 1.0f} : col_accent, theme.font_caption)) {
                        start_eyedropper(EyedropperMode::EmitterSourceMesh, selected,
                                         "Eyedropper ON: Click any Mesh / GLB in Viewport or Outliner to emit it!");
                    }
                    draw_eyedropper_icon(ui, ix + 14.0f * sc, iy + 12.0f * sc, 12.5f * sc,
                                         src_pick ? Vec4{0.05f, 0.12f, 0.14f, 1.0f} : Vec4{0.22f, 0.96f, 0.90f, 1.0f});
                }
                if (btn(ix + b2w + g2, iy, b2w, 24 * sc, "Bind GLB -> Slot 6", ent.emitter->custom_slot_mesh.id != 0u, em_cyan, theme.font_caption)) {
                    (void)bind_custom_mesh_slot_to_emitter(selected);
                }
                iy += 30 * sc;

                // Emitter Shape Selector (including Mesh Surface Emitter!)
                ui.text(ix, iy, "Emitter Shape & Mesh Surface", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                for (int si = 0; si < 6; ++si) {
                    const auto sh_v = static_cast<physics::EmitterShape>(si);
                    const f32 sxp = ix + static_cast<f32>(si % 3) * (p3w + p3g);
                    const f32 syp = iy + static_cast<f32>(si / 3) * (22 * sc + 4 * sc);
                    if (btn(sxp, syp, p3w, 22 * sc, physics::emitter_shape_name(sh_v), ec.shape == sh_v, em_cyan, theme.font_caption)) {
                        ec.shape = sh_v;
                    }
                }
                iy += (22 * sc + 4 * sc) * 2.0f + 2 * sc;
                if (ec.shape == physics::EmitterShape::MeshSurface) {
                    const usize sp_cnt = live_em ? live_em->surface_point_count() : 0u;
                    const bool sp_pick = (eyedropper_mode_ == EyedropperMode::EmitterSurfaceMesh && eyedropper_owner_idx_ == selected);
                    const std::string surf_lbl = sp_pick
                        ? std::string("    Picking Surface... (Click Object)")
                        : ((sp_cnt > 0u) ? std::format("    Pick Surface ({}, {} pts)", ent.emitter->surface_source_label, sp_cnt)
                                         : std::string("    Pick Surface Mesh (Eyedropper)"));
                    if (btn(ix, iy, iw, 24 * sc, surf_lbl, sp_pick || sp_cnt > 0u, sp_pick ? Vec4{0.22f, 0.96f, 0.90f, 1.0f} : col_green, theme.font_caption)) {
                        start_eyedropper(EyedropperMode::EmitterSurfaceMesh, selected,
                                         "Eyedropper ON: Click any Mesh in Viewport or Outliner to bind as Emitter Surface!");
                    }
                    draw_eyedropper_icon(ui, ix + 15.0f * sc, iy + 12.0f * sc, 13.0f * sc,
                                         sp_pick ? Vec4{0.05f, 0.12f, 0.14f, 1.0f} : Vec4{0.22f, 0.96f, 0.90f, 1.0f});
                    iy += 29 * sc;
                }

                // ---- Physics Pour / Brush Tool (Direct Viewport Set Dressing!) ----
                ui.text(ix, iy, "Physics Pour Brush (Set Dressing)", theme.font_caption * sc, col_green);
                iy += 16 * sc;
                if (cta(ix, iy, iw, 28 * sc,
                        ent.emitter->brush_mode ? "Physics Pour Brush: ACTIVE (LMB Paint, Esc Exit)" : "Enable Physics Pour Brush (Paint Bodies)",
                        ent.emitter->brush_mode ? col_green : col_accent, theme.font_label)) {
                    ent.emitter->brush_mode = !ent.emitter->brush_mode;
                    if (ent.emitter->brush_mode) {
                        ent.emitter->cfg.active = false; // pause automatic nozzle so brush has full control!
                        physics_sim_in_editor_ = true;
                        toast("Physics Brush ON: Hold Left-Click on any surface to pour rigid bodies! Press Esc to exit.");
                    }
                }
                iy += 33 * sc;
                if (ent.emitter->brush_mode) {
                    if (slider(6715, ix, iy, iw, sh_row, "Brush Radius", ent.emitter->brush_radius, 0.12f, 3.0f, col_green, "%.2f m")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6716, ix, iy, iw, sh_row, "Drop Height",  ent.emitter->brush_drop_height, 0.20f, 4.0f, em_cyan, "%.2f m")) {}
                    iy += sh_row + 6 * sc;
                }

                // ---- Ultra-Compact Timeline Cache & Instant Scrubbing (36 B/body/frame!) ----
                {
                    auto& em_ref = get_or_create_rigid_emitter(ent);
                    const u32 c_frames = em_ref.cached_frame_count();
                    const f32 c_mb = static_cast<f32>(em_ref.cache_memory_bytes()) / (1024.0f * 1024.0f);
                    ui.text(ix, iy,
                            std::format("Timeline Cache ({} / {} fr  |  {:.2f} MB)", c_frames, em_ref.max_cache_frames(), c_mb),
                            theme.font_caption * sc, col_amber);
                    iy += 16 * sc;
                    const bool rec = em_ref.is_recording();
                    const bool pb = em_ref.is_playback();
                    if (btn(ix, iy, p3w, 23 * sc, rec ? "Stop Rec" : "Rec Cache", rec, col_danger, theme.font_caption)) {
                        if (rec) {
                            em_ref.stop_recording();
                        } else {
                            em_ref.start_recording(360u);
                            ec.active = true;
                            physics_sim_in_editor_ = true;
                            toast("Recording compact physics cache (up to 360 frames)...");
                        }
                    }
                    if (btn(ix + p3w + p3g, iy, p3w, 23 * sc, pb ? "Live Sim" : "Scrub Mode", pb, col_amber, theme.font_caption)) {
                        if (c_frames > 0u) {
                            em_ref.set_playback(!pb);
                            ent.emitter->cache_autoplay = false;
                        } else {
                            toast("Click 'Rec Cache' first to record frames!");
                        }
                    }
                    if (btn(ix + (p3w + p3g) * 2.0f, iy, p3w, 23 * sc, "Clear Cache", false, col_muted, theme.font_caption)) {
                        em_ref.clear_cache();
                        ent.emitter->cache_autoplay = false;
                    }
                    iy += 27 * sc;
                    if (btn(ix, iy, b2w, 22 * sc, "Save .novasim", false, em_cyan, theme.font_caption)) {
                        (void)save_emitter_cache_dialog(selected);
                    }
                    if (btn(ix + b2w + g2, iy, b2w, 22 * sc, "Load .novasim", !ent.emitter->cache_file_path.empty(), col_accent, theme.font_caption)) {
                        (void)load_emitter_cache_dialog(selected);
                    }
                    iy += 27 * sc;
                    if (c_frames > 1u) {
                        f32 scrub_f = static_cast<f32>(em_ref.playback_frame());
                        if (slider(6717, ix, iy, iw, sh_row, "Scrub Frame", scrub_f, 0.0f, static_cast<f32>(c_frames - 1u), col_amber, "%.0f")) {
                            em_ref.set_playback(true);
                            ent.emitter->cache_autoplay = false;
                            em_ref.set_playback_frame(static_cast<u32>(std::lround(scrub_f)));
                        }
                        iy += sh_row + 5 * sc;
                        if (btn(ix, iy, iw, 22 * sc,
                                (pb && ent.emitter->cache_autoplay) ? "Cache Playback: PLAYING (Loop)" : "Play Cached Simulation (Zero CPU)",
                                pb && ent.emitter->cache_autoplay, col_green, theme.font_caption)) {
                            if (!pb) em_ref.set_playback(true);
                            ent.emitter->cache_autoplay = !ent.emitter->cache_autoplay;
                        }
                        iy += 28 * sc;
                    }
                }

                // Core Emission & Pool Sliders
                f32 max_active_f = static_cast<f32>(ec.max_active);
                f32 burst_f = static_cast<f32>(ec.burst_count);
                if (slider(6701, ix, iy, iw, sh_row, "Rate (/s)",       ec.rate,            0.0f, 200.0f, em_cyan,    "%.1f")) {}
                iy += sh_row + 5 * sc;
                if (slider(6702, ix, iy, iw, sh_row, "Max Pool",        max_active_f,      10.0f, 4000.0f, col_accent, "%.0f")) {
                    ec.max_active = static_cast<u32>(std::clamp(std::lround(max_active_f), 10L, 4000L));
                }
                iy += sh_row + 5 * sc;
                if (slider(6703, ix, iy, iw, sh_row, "Burst Count",     burst_f,            1.0f, 200.0f,  col_amber,  "%.0f")) {
                    ec.burst_count = static_cast<u32>(std::clamp(std::lround(burst_f), 1L, 200L));
                }
                iy += sh_row + 5 * sc;
                if (slider(6704, ix, iy, iw, sh_row, "Lifetime (0=Inf)",ec.lifetime,        0.0f, 30.0f,   col_muted,  "%.1fs")) {}
                iy += sh_row + 5 * sc;
                if (slider(6705, ix, iy, iw, sh_row, "Launch Speed",    ec.initial_speed,   0.0f, 35.0f,   col_green,  "%.1f m/s")) {}
                iy += sh_row + 5 * sc;
                if (slider(6706, ix, iy, iw, sh_row, "Spread Angle",    ec.spread_deg,      0.0f, 180.0f,  col_accent, "%.0f deg")) {}
                iy += sh_row + 5 * sc;
                if (slider(6707, ix, iy, iw, sh_row, "Angular Spin",    ec.angular_speed,   0.0f, 25.0f,   col_amber,  "%.1f")) {}
                iy += sh_row + 5 * sc;
                if (slider(6708, ix, iy, iw, sh_row, "Scale Min",       ec.scale_min,       0.05f, 2.0f,   em_cyan,    "%.2f")) {
                    if (ec.scale_max < ec.scale_min) ec.scale_max = ec.scale_min;
                }
                iy += sh_row + 5 * sc;
                if (slider(6709, ix, iy, iw, sh_row, "Scale Max",       ec.scale_max,       0.05f, 2.5f,   em_cyan,    "%.2f")) {
                    if (ec.scale_min > ec.scale_max) ec.scale_min = ec.scale_max;
                }
                iy += sh_row + 5 * sc;
                if (slider(6710, ix, iy, iw, sh_row, "Bounciness",      ec.restitution,     0.0f, 1.0f,    col_green,  "%.2f")) {}
                iy += sh_row + 5 * sc;
                if (slider(6711, ix, iy, iw, sh_row, "Friction",        ec.friction,        0.0f, 1.5f,    col_amber,  "%.2f")) {}
                iy += sh_row + 5 * sc;
                if (slider(6712, ix, iy, iw, sh_row, "Gravity Scale",   ec.gravity_scale,  -2.0f, 3.0f,    col_accent, "%.2fx")) {}
                iy += sh_row + 8 * sc;

                // Safety & Determinism Toggles
                if (btn(ix, iy, b2w, 23 * sc, ec.overlap_free_spawn ? "Overlap-Free: ON" : "Overlap-Free: OFF",
                        ec.overlap_free_spawn, col_green, theme.font_caption)) {
                    ec.overlap_free_spawn = !ec.overlap_free_spawn;
                }
                if (btn(ix + b2w + g2, iy, b2w, 23 * sc, ec.recycle_oldest ? "Recycle Pool: ON" : "Recycle Pool: OFF",
                        ec.recycle_oldest, col_accent, theme.font_caption)) {
                    ec.recycle_oldest = !ec.recycle_oldest;
                }
                iy += 27 * sc;
                if (btn(ix, iy, b2w, 23 * sc, ent.emitter->casts_shadow ? "Shadows + RT: ON" : "Shadows + RT: OFF",
                        ent.emitter->casts_shadow, em_cyan, theme.font_caption)) {
                    ent.emitter->casts_shadow = !ent.emitter->casts_shadow;
                }
                if (btn(ix + b2w + g2, iy, b2w, 23 * sc, std::format("Next Seed ({})", ec.seed),
                        false, col_amber, theme.font_caption)) {
                    ec.seed = ec.seed * 1664525u + 1013904223u;
                    ec.seed = (ec.seed % 9999u) + 1u;
                }
                iy += 27 * sc;
                if (btn(ix, iy, b2w, 23 * sc, ec.stick_on_impact ? "Stick on Impact: ON" : "Stick on Impact: OFF",
                        ec.stick_on_impact, {0.96f, 0.56f, 0.24f, 1.0f}, theme.font_caption)) {
                    ec.stick_on_impact = !ec.stick_on_impact;
                }
                if (btn(ix + b2w + g2, iy, b2w, 23 * sc, ec.emit_impact_events ? "Impact Sparks: ON" : "Impact Sparks: OFF",
                        ec.emit_impact_events, col_amber, theme.font_caption)) {
                    ec.emit_impact_events = !ec.emit_impact_events;
                }
                iy += 30 * sc;

                // Built-In MoGraph Force Field (Attractor / Repulsor / Vortex / Wind / Turbulence + Flock Swarm + Growing Clusters!)
                ui.text(ix, iy, "Force Field, Flock Swarm & Growing Clusters", theme.font_caption * sc, {1.00f, 0.44f, 0.82f, 1.0f});
                iy += 16 * sc;
                for (int fi = 0; fi < 6; ++fi) {
                    const auto ft = static_cast<physics::EmitterFieldType>(fi);
                    const f32 fxp = ix + static_cast<f32>(fi % 3) * (p3w + p3g);
                    const f32 fyp = iy + static_cast<f32>(fi / 3) * (22 * sc + 4 * sc);
                    if (btn(fxp, fyp, p3w, 22 * sc, physics::emitter_field_name(ft),
                            ec.field_type == ft, {1.00f, 0.44f, 0.82f, 1.0f}, theme.font_caption)) {
                        ec.field_type = ft;
                    }
                }
                iy += (22 * sc + 4 * sc) * 2.0f + 4 * sc;
                const bool is_flock = (ec.field_type == physics::EmitterFieldType::FlockSwarm);
                if (cta(ix, iy, iw, 27 * sc,
                        is_flock ? "Flock Swarm (Starlings / Fish Boids): ACTIVE" : "Enable Organic Flock Swarm (Birds / Fish)",
                        is_flock ? col_green : em_cyan, theme.font_label)) {
                    ec.field_type = is_flock ? physics::EmitterFieldType::None : physics::EmitterFieldType::FlockSwarm;
                    if (ec.field_type == physics::EmitterFieldType::FlockSwarm) {
                        rigid_world_.wake_all();
                        physics_sim_in_editor_ = true;
                        toast("Organic Flock Swarm ACTIVE — Boids murmuration with wall/floor avoidance!");
                    }
                }
                iy += 31 * sc;
                const bool is_cluster = (ec.field_type == physics::EmitterFieldType::GrowingClusters);
                if (cta(ix, iy, iw, 27 * sc,
                        is_cluster ? "Growing & Attracting Clusters: ACTIVE" : "Enable Growing & Attracting Clusters",
                        is_cluster ? col_green : Vec4{1.00f, 0.44f, 0.82f, 1.0f}, theme.font_label)) {
                    ec.field_type = is_cluster ? physics::EmitterFieldType::None : physics::EmitterFieldType::GrowingClusters;
                    if (ec.field_type == physics::EmitterFieldType::GrowingClusters) {
                        rigid_world_.wake_all();
                        physics_sim_in_editor_ = true;
                        toast("Growing & Attracting Clusters ACTIVE — smooth inflation + tightly packed cores!");
                    }
                }
                iy += 32 * sc;
                if (ec.field_type == physics::EmitterFieldType::FlockSwarm) {
                    // Instant 1-click Starlings (Sky Murmuration) & Fish School (Fluid) presets!
                    if (btn(ix, iy, b2w, 23 * sc, "Preset: Starlings (Sky)", false, em_cyan, theme.font_caption)) {
                        ec.flock_cruise_speed = 7.4f;
                        ec.flock_separation = 2.55f;
                        ec.flock_sep_radius = 1.15f;
                        ec.flock_alignment = 1.95f;
                        ec.flock_cohesion = 1.10f;
                        ec.flock_neighbor_radius = 3.8f;
                        ec.flock_wander = 1.85f;
                        ec.field_radius = 14.0f;
                        ec.field_strength = 20.0f;
                        ec.flock_align_orientation = true;
                        ec.flock_avoid_obstacles = true;
                        rigid_world_.wake_all();
                        toast("Flock Preset: Starling Murmuration (wide fast swooping waves!)");
                    }
                    if (btn(ix + b2w + g2, iy, b2w, 23 * sc, "Preset: Fish School", false, col_green, theme.font_caption)) {
                        ec.flock_cruise_speed = 4.6f;
                        ec.flock_separation = 2.95f;
                        ec.flock_sep_radius = 0.85f;
                        ec.flock_alignment = 2.40f;
                        ec.flock_cohesion = 1.45f;
                        ec.flock_neighbor_radius = 2.8f;
                        ec.flock_wander = 1.15f;
                        ec.field_radius = 10.0f;
                        ec.field_strength = 18.0f;
                        ec.flock_align_orientation = true;
                        ec.flock_avoid_obstacles = true;
                        rigid_world_.wake_all();
                        toast("Flock Preset: Fish School (tight synchronized fluid schooling!)");
                    }
                    iy += 28 * sc;
                    if (slider(6718, ix, iy, iw, sh_row, "Cruise Speed",    ec.flock_cruise_speed,    1.0f, 18.0f, col_green,  "%.1f m/s")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6719, ix, iy, iw, sh_row, "Separation",      ec.flock_separation,      0.0f, 6.0f,  em_cyan,    "%.2f")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6720, ix, iy, iw, sh_row, "Spacing Radius",  ec.flock_sep_radius,      0.25f, 3.0f, em_cyan,    "%.2f m")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6721, ix, iy, iw, sh_row, "Alignment",       ec.flock_alignment,       0.0f, 5.0f,  col_accent, "%.2f")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6722, ix, iy, iw, sh_row, "Cohesion",        ec.flock_cohesion,        0.0f, 4.0f,  col_amber,  "%.2f")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6723, ix, iy, iw, sh_row, "Swarm Flow Wave", ec.flock_wander,          0.0f, 4.0f,  {1.00f, 0.44f, 0.82f, 1.0f}, "%.2f")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6714, ix, iy, iw, sh_row, "Flock Area",      ec.field_radius,          3.0f, 30.0f, col_accent, "%.1f m")) {}
                    iy += sh_row + 6 * sc;
                    if (btn(ix, iy, b2w, 22 * sc, ec.flock_align_orientation ? "Bank + Nose Align: ON" : "Bank + Nose Align: OFF",
                            ec.flock_align_orientation, em_cyan, theme.font_caption)) {
                        ec.flock_align_orientation = !ec.flock_align_orientation;
                    }
                    if (btn(ix + b2w + g2, iy, b2w, 22 * sc, ec.flock_avoid_obstacles ? "Avoid Walls/Floor: ON" : "Avoid Walls/Floor: OFF",
                            ec.flock_avoid_obstacles, col_green, theme.font_caption)) {
                        ec.flock_avoid_obstacles = !ec.flock_avoid_obstacles;
                    }
                    iy += 28 * sc;
                } else if (ec.field_type == physics::EmitterFieldType::GrowingClusters) {
                    // Instant 1-click MoGraph Presets (Berry / Bubble Core & Multi-Pod Orbiting Crystals!)
                    if (btn(ix, iy, b2w, 23 * sc, "Preset: Berry Core", false, {1.00f, 0.44f, 0.82f, 1.0f}, theme.font_caption)) {
                        ent.emitter->multi_mesh_mode = false;
                        ent.emitter->mesh_preset = 1u; // Sphere
                        (void)resolve_emitter_mesh(ent, world);
                        ent.emitter->color_variation = true;
                        ent.emitter->color_palette = 1u; // Jewels
                        ensure_rigid_emitter_palettes(world);
                        ec.shape = physics::EmitterShape::Sphere;
                        ec.shape_extents = {0.75f, 0.75f, 0.75f};
                        ec.scale_min = 0.20f;
                        ec.scale_max = 0.44f;
                        ec.rate = 28.0f;
                        ec.overlap_free_spawn = true;
                        ec.cluster_count = 1u;
                        ec.cluster_grow_time = 0.85f;
                        ec.cluster_attract = 18.0f;
                        ec.cluster_damping = 3.0f;
                        ec.cluster_packing = 1.04f;
                        ec.cluster_pulse = 0.08f;
                        ec.cluster_zero_g = true;
                        ec.active = true;
                        physics_sim_in_editor_ = true;
                        rigid_world_.wake_all();
                        toast("Cluster Preset: Berry / Bubble Core (tight elastic jewel cluster!)");
                    }
                    if (btn(ix + b2w + g2, iy, b2w, 23 * sc, "Preset: Multi-Pod", false, em_cyan, theme.font_caption)) {
                        ent.emitter->multi_mesh_mode = true;
                        sync_emitter_variant_specs(ent);
                        ent.emitter->color_variation = true;
                        ent.emitter->color_palette = 2u; // Metals
                        ensure_rigid_emitter_palettes(world);
                        ec.shape = physics::EmitterShape::Sphere;
                        ec.shape_extents = {1.40f, 1.40f, 1.40f};
                        ec.scale_min = 0.22f;
                        ec.scale_max = 0.46f;
                        ec.rate = 32.0f;
                        ec.overlap_free_spawn = true;
                        ec.field_radius = 12.0f;
                        ec.cluster_count = 3u;
                        ec.cluster_grow_time = 1.15f;
                        ec.cluster_attract = 15.0f;
                        ec.cluster_damping = 2.6f;
                        ec.cluster_packing = 1.12f;
                        ec.cluster_pulse = 0.12f;
                        ec.cluster_zero_g = true;
                        ec.active = true;
                        physics_sim_in_editor_ = true;
                        rigid_world_.wake_all();
                        toast("Cluster Preset: 3 Orbiting Metallic Crystal Pods!");
                    }
                    iy += 28 * sc;
                    if (slider(6724, ix, iy, iw, sh_row, "Grow Time",       ec.cluster_grow_time, 0.15f, 4.0f,  col_green,  "%.2fs")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6725, ix, iy, iw, sh_row, "Attract Pull",    ec.cluster_attract,   1.0f,  50.0f, {1.00f, 0.44f, 0.82f, 1.0f}, "%.1f")) {}
                    iy += sh_row + 5 * sc;
                    {
                        f32 pods_f = static_cast<f32>(std::clamp(ec.cluster_count, 1u, 5u));
                        if (slider(6726, ix, iy, iw, sh_row, "Cluster Pods", pods_f, 1.0f, 5.0f, em_cyan, "%.0f")) {
                            ec.cluster_count = static_cast<u32>(std::clamp(static_cast<int>(std::lround(pods_f)), 1, 5));
                            rigid_world_.wake_all();
                        }
                    }
                    iy += sh_row + 5 * sc;
                    if (slider(6727, ix, iy, iw, sh_row, "Packing Space",   ec.cluster_packing,   0.80f, 1.60f, col_amber,  "%.2fx")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6728, ix, iy, iw, sh_row, "Organic Pulse",   ec.cluster_pulse,     0.0f,  0.35f, col_accent, "%.2f")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6729, ix, iy, iw, sh_row, "Cluster Damping", ec.cluster_damping,   0.4f,  8.0f,  em_cyan,    "%.1f")) {}
                    iy += sh_row + 6 * sc;
                    if (btn(ix, iy, b2w, 22 * sc, ec.cluster_zero_g ? "Zero-G Float: ON" : "Floor Gravity: ON",
                            ec.cluster_zero_g, col_green, theme.font_caption)) {
                        ec.cluster_zero_g = !ec.cluster_zero_g;
                        rigid_world_.wake_all();
                    }
                    if (btn(ix + b2w + g2, iy, b2w, 22 * sc, "Burst Cluster!", false, {1.00f, 0.44f, 0.82f, 1.0f}, theme.font_caption)) {
                        burst_rigid_emitter(selected, world);
                        rigid_world_.wake_all();
                    }
                    iy += 28 * sc;
                } else if (ec.field_type != physics::EmitterFieldType::None) {
                    if (slider(6713, ix, iy, iw, sh_row, "Field Strength", ec.field_strength, 0.0f, 80.0f, {1.00f, 0.44f, 0.82f, 1.0f}, "%.1f")) {}
                    iy += sh_row + 5 * sc;
                    if (slider(6714, ix, iy, iw, sh_row, "Field Radius",   ec.field_radius,   1.0f, 30.0f, col_accent, "%.1f m")) {}
                    iy += sh_row + 5 * sc;
                }
                } // end NOVA Classic RigidEmitter branch
            } else if (ent.kind == EntityKind::Disintegrator) {
                // ---- NOVA DISINTEGRATION FX (Logo & Mesh Dissolve Editing Tool!) ----
                const Vec4 ice_col{0.46f, 0.86f, 1.00f, 1.0f};
                auto& dc = ent.disintegrator->cfg;
                auto& sys = get_or_create_disintegrator(ent);
                const auto st = sys.stats();

                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "Disintegration FX (Logo & Mesh Dissolve)", theme.font_body * sc, ice_col);
                iy += 22 * sc;

                ui.rect_rounded(ix, iy, iw, 44 * sc, 6 * sc, col_card, col_border, 1.0f);
                ui.text(ix + 10 * sc, iy + 5 * sc,
                        std::format("Grains: {}  |  Solid: {}  |  Freed: {}", st.total_grains, st.frozen_grains, st.freed_grains),
                        theme.font_label * sc, col_text);
                ui.text(ix + 10 * sc, iy + 23 * sc,
                        std::format("Source: {}  |  Look: {}  |  Sweep: {:.0f}%",
                                    ent.disintegrator->from_mesh ? ent.disintegrator->target_mesh_label : ent.disintegrator->text,
                                    physics::disintegration_look_name(dc.look), dc.sweep_progress * 100.0f),
                        theme.font_caption * sc, ice_col);
                iy += 52 * sc;

                // 1-Click Photorealistic Desert Sand & Pitch-Black Ice Cinema Studio Buttons
                const Vec4 sand_col{0.94f, 0.72f, 0.36f, 1.0f};
                if (cta(ix, iy, iw, 28 * sc, "Preset: Realistic Desert Sand (25k Grains + Dunes)", sand_col, theme.font_label)) {
                    setup_disintegration_sand_preset(selected, world);
                }
                iy += 32 * sc;
                if (cta(ix, iy, iw, 26 * sc, "Setup Pitch-Black Ice Cinema Studio (24k Shards)", ice_col, theme.font_label)) {
                    setup_disintegration_cinema_demo(selected, world);
                }
                iy += 32 * sc;

                // Playback & Dissolve / Reassemble Action Row
                const f32 g2 = 6.0f * sc;
                const f32 b2w = (iw - g2) * 0.5f;
                const f32 bh = 25.0f * sc;
                if (btn(ix, iy, b2w, bh, "Trigger Sweep", false, col_green, theme.font_label)) {
                    sys.config() = dc;
                    sys.trigger_sweep(ent.position, ent.orientation(), ent.scale);
                    dc = sys.config();
                }
                if (btn(ix + b2w + g2, iy, b2w, bh, "Reset Solid", false, col_amber, theme.font_label)) {
                    sys.config() = dc;
                    sys.reset_solid(ent.position, ent.orientation(), ent.scale);
                    dc = sys.config();
                }
                iy += bh + 5 * sc;
                if (btn(ix, iy, b2w, bh, dc.playing ? "Sim: PLAYING" : "Sim: PAUSED", dc.playing, col_accent, theme.font_label)) {
                    dc.playing = !dc.playing;
                }
                if (btn(ix + b2w + g2, iy, b2w, bh, dc.reverse_reassemble ? "Reassembling..." : "Reassemble!",
                        dc.reverse_reassemble, {0.96f, 0.56f, 0.24f, 1.0f}, theme.font_label)) {
                    dc.reverse_reassemble = !dc.reverse_reassemble;
                    dc.playing = true;
                }
                iy += bh + 10 * sc;

                // Visual Look Switcher (7 Photorealistic Materials: Desert Sand, Volcanic Ash, Ice Crystal, Heatmap, Ruby, Gold, Ember!)
                ui.text(ix, iy, "Visual Material Look (1-Draw-Call Micro-Grains)", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                static constexpr physics::DisintegrationLook kLooksOrder[7] = {
                    physics::DisintegrationLook::DesertSand,
                    physics::DisintegrationLook::VolcanicAsh,
                    physics::DisintegrationLook::IceCrystal,
                    physics::DisintegrationLook::Heatmap,
                    physics::DisintegrationLook::RubyJewel,
                    physics::DisintegrationLook::PreciousGold,
                    physics::DisintegrationLook::MoltenEmber,
                };
                const f32 lg = 4.0f * sc;
                const f32 lw4 = (iw - lg * 3.0f) * 0.25f;
                const f32 lw3 = (iw - lg * 2.0f) / 3.0f;
                for (int li = 0; li < 7; ++li) {
                    const auto lv = kLooksOrder[li];
                    const bool row2 = (li >= 4);
                    const f32 bx = ix + static_cast<f32>(row2 ? (li - 4) : li) * ((row2 ? lw3 : lw4) + lg);
                    const f32 by = iy + (row2 ? (24.0f * sc) : 0.0f);
                    const f32 bw = row2 ? lw3 : lw4;
                    const Vec4 lcol = (lv == physics::DisintegrationLook::DesertSand)   ? sand_col
                                    : (lv == physics::DisintegrationLook::VolcanicAsh)  ? Vec4{0.62f, 0.60f, 0.58f, 1.0f}
                                    : (lv == physics::DisintegrationLook::Heatmap)      ? Vec4{0.96f, 0.22f, 0.22f, 1.0f}
                                    : (lv == physics::DisintegrationLook::RubyJewel)    ? Vec4{0.96f, 0.24f, 0.56f, 1.0f}
                                    : (lv == physics::DisintegrationLook::PreciousGold) ? Vec4{0.98f, 0.78f, 0.28f, 1.0f}
                                    : (lv == physics::DisintegrationLook::MoltenEmber)  ? Vec4{1.00f, 0.46f, 0.12f, 1.0f}
                                                                                        : ice_col;
                    if (btn(bx, by, bw, 21 * sc, physics::disintegration_look_name(lv), dc.look == lv, lcol, theme.font_caption)) {
                        dc.look = lv;
                    }
                }
                iy += 50 * sc;

                // Editable Source: Custom 3D Text OR ANY Scene Mesh / GLB!
                ui.text(ix, iy, "Target Source (TrueType 3D Text or Any Mesh/GLB)", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                const f32 tb_w = iw - 92.0f * sc;
                if (uictx.text_input_box(9360u, ix, iy, tb_w, 26 * sc, ent.disintegrator->text,
                                         "Text (e.g. NOUR / NOVA)", input, focused_text_id, false, nullptr, ui_time_sec_)) {
                    scene_dirty = true;
                }
                if (btn(ix + tb_w + 6 * sc, iy, 86 * sc, 26 * sc, "Rebuild Text", !ent.disintegrator->from_mesh, sand_col, theme.font_caption)) {
                    rebuild_disintegrator_text(selected, world);
                }
                iy += 31 * sc;
                {
                    const bool dis_pick = (eyedropper_mode_ == EyedropperMode::DisintegratorTarget && eyedropper_owner_idx_ == selected);
                    const f32 near_w = 64.0f * sc;
                    const f32 pick_w = iw - near_w - 5.0f * sc;
                    const Vec4 pip_col{0.22f, 0.96f, 0.90f, 1.0f};
                    if (btn(ix, iy, pick_w, 25 * sc,
                            dis_pick ? "    Click Character / Mesh..." : "    Pick Object / Character",
                            dis_pick || ent.disintegrator->from_mesh,
                            dis_pick ? pip_col : col_accent, theme.font_caption)) {
                        start_eyedropper(EyedropperMode::DisintegratorTarget, selected,
                                         "Eyedropper ON: Click ANY Character or Mesh in Viewport or Outliner to dissolve it!");
                    }
                    draw_eyedropper_icon(ui, ix + 15.0f * sc, iy + 12.5f * sc, 13.5f * sc,
                                         dis_pick ? Vec4{0.05f, 0.12f, 0.14f, 1.0f} : pip_col);
                    if (btn(ix + pick_w + 5.0f * sc, iy, near_w, 25 * sc, "Nearest", false, col_muted, theme.font_caption)) {
                        (void)bind_nearest_mesh_to_disintegrator(selected, world, ent.disintegrator->hide_source_on_bind);
                    }
                }
                iy += 29 * sc;
                if (btn(ix, iy, b2w, 22 * sc, dc.live_original_dissolve ? "Live Original Dissolve: ON" : "Grain Sculpture Mode",
                        dc.live_original_dissolve, col_green, theme.font_caption)) {
                    dc.live_original_dissolve = !dc.live_original_dissolve;
                    ent.disintegrator->hide_source_on_bind = !dc.live_original_dissolve;
                    if (dc.live_original_dissolve) restore_disintegrator_source(selected);
                    sys.config() = dc;
                    sys.reset_solid(ent.position, ent.orientation(), ent.scale);
                    sync_disintegrator_gpu_mesh(ent, sys, world, true);
                }
                if (btn(ix + b2w + g2, iy, b2w, 22 * sc, "Restore Original", ent.disintegrator->source_entity_guid != 0u, col_amber, theme.font_caption)) {
                    restore_disintegrator_source(selected);
                }
                iy += 28 * sc;

                // Effector Box Sweep Axis (X | Z Front->Back for Cars/Jets | Top-Down Y for Characters!)
                {
                    const f32 ag = 4.0f * sc;
                    const f32 aw3 = (iw - ag * 2.0f) / 3.0f;
                    static constexpr const char* kAxNames[3] = {"Axis: X", "Axis: Z (Car)", "Top-Down (Y)"};
                    for (u8 ai = 0u; ai < 3u; ++ai) {
                        if (btn(ix + (aw3 + ag) * static_cast<f32>(ai), iy, aw3, 21 * sc,
                                kAxNames[ai], dc.sweep_axis == ai, ice_col, theme.font_caption)) {
                            dc.sweep_axis = ai;
                        }
                    }
                    iy += 26 * sc;
                }

                // Effector Box Sweep & Physics Sliders
                if (slider(6751, ix, iy, iw, sh_row, "Sweep Position",  dc.sweep_progress, 0.0f, 1.0f,   ice_col,    "%.2f")) {
                    dc.auto_sweep = false;
                }
                iy += sh_row + 5 * sc;
                if (btn(ix, iy, b2w, 22 * sc, dc.auto_sweep ? "Auto-Sweep: ON" : "Auto-Sweep: MANUAL", dc.auto_sweep, col_green, theme.font_caption)) {
                    dc.auto_sweep = !dc.auto_sweep;
                }
                if (btn(ix + b2w + g2, iy, b2w, 22 * sc, dc.sweep_left_to_right ? "Sweep: Left -> Right" : "Sweep: Right -> Left", false, col_accent, theme.font_caption)) {
                    dc.sweep_left_to_right = !dc.sweep_left_to_right;
                }
                iy += 27 * sc;
                if (slider(6752, ix, iy, iw, sh_row, "Sweep Speed",     dc.sweep_speed,    0.04f, 1.5f,  ice_col,    "%.2f")) {}
                iy += sh_row + 5 * sc;
                if (slider(6753, ix, iy, iw, sh_row, "Wind Force",      dc.wind_strength,  0.0f, 25.0f,  col_green,  "%.1f")) {}
                iy += sh_row + 5 * sc;
                if (slider(6754, ix, iy, iw, sh_row, "Curl Turbulence", dc.curl_strength,  0.0f, 20.0f,  {1.00f, 0.44f, 0.82f, 1.0f}, "%.1f")) {}
                iy += sh_row + 5 * sc;
                if (slider(6755, ix, iy, iw, sh_row, "Gravity Y",       dc.gravity_y,     -15.0f, 4.0f,  col_amber,  "%.2f")) {}
                iy += sh_row + 5 * sc;
                if (slider(6756, ix, iy, iw, sh_row, "Edge Erosion",    dc.edge_noise,     0.0f, 1.5f,   col_accent, "%.2f")) {}
                iy += sh_row + 5 * sc;
                if (slider(6757, ix, iy, iw, sh_row, "Grain Size (m)",  dc.grain_size,     0.005f, 0.080f, sand_col, "%.3f")) {
                    sys.rescale_grains(dc.grain_size);
                }
                iy += sh_row + 5 * sc;
                f32 gcnt_f = static_cast<f32>(dc.target_grains);
                if (slider(6758, ix, iy, iw, sh_row, "Grain Count",     gcnt_f,            1000.0f, 45000.0f, col_amber, "%.0f")) {
                    dc.target_grains = static_cast<u32>(std::clamp(std::lround(gcnt_f), 1000L, 45000L));
                }
                iy += sh_row + 5 * sc;
                if (slider(6759, ix, iy, iw, sh_row, "Fade Time (0=Dune)", dc.fade_time,   0.0f, 12.0f,  col_muted,  "%.1fs")) {}
                iy += sh_row + 7 * sc;
                if (btn(ix, iy, iw, 23 * sc, dc.granular_pileup ? "3D Sand Dune Pileup (Angle of Repose): ON" : "3D Sand Dune Pileup: OFF (Floaty Bounce)",
                        dc.granular_pileup, sand_col, theme.font_caption)) {
                    dc.granular_pileup = !dc.granular_pileup;
                }
                iy += 27 * sc;
                if (btn(ix, iy, b2w, 22 * sc, ent.disintegrator->emit_mist ? "Sand/Ice Dust Mist: ON" : "Sand/Ice Dust Mist: OFF",
                        ent.disintegrator->emit_mist, ice_col, theme.font_caption)) {
                    ent.disintegrator->emit_mist = !ent.disintegrator->emit_mist;
                }
                if (btn(ix + b2w + g2, iy, b2w, 22 * sc, ent.disintegrator->casts_shadow ? "Shadows + RT: ON" : "Shadows + RT: OFF",
                        ent.disintegrator->casts_shadow, col_accent, theme.font_caption)) {
                    ent.disintegrator->casts_shadow = !ent.disintegrator->casts_shadow;
                }
                iy += 28 * sc;
            } else if ((m_bottle_.id != 0 && ent.mesh.id == m_bottle_.id) ||
                       (m_cup_.id != 0 && ent.mesh.id == m_cup_.id) ||
                       (m_cork_.id != 0 && ent.mesh.id == m_cork_.id) ||
                       (m_ice_.id != 0 && ent.mesh.id == m_ice_.id)) {
                // ---- NOVA PRISM GLASS BOTTLE + DRINKING CUP + POUR GAME INSPECTOR
                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "Glass & Liquid Simulation", theme.font_body * sc, renderer::kNovaStudioTheme.accent_text);
                iy += 22 * sc;
                ui.rect_rounded(ix, iy, iw, 28 * sc, 6 * sc, col_card, col_border, 1.0f);
                ui.text(ix + 10 * sc, iy + 6 * sc,
                        std::format("Bottle {:.0f}ml | Cup {:.0f}ml | Ice {} | {}",
                                    liquid_sim_.fill() * 750.0f, cup_fill_ * 260.0f,
                                    liquid_sim_.ice().size(),
                                    liquid_sim_.cork_out() ? "Open" : "Corked"),
                        theme.font_label * sc, col_text);
                iy += 34 * sc;

                // One-click Drink Presets (exact Glass Bottle (10).html drinks!)
                const f32 bp4 = (iw - 12 * sc) / 4.0f;
                if (btn(ix, iy, bp4, 24 * sc, "Water", false, col_accent, theme.font_label)) {
                    ui_tint_ = {0.92f, 0.98f, 1.00f}; ui_liquid_abs_ = 0.28f; ui_liquid_ior_ = 1.333f;
                }
                if (btn(ix + (bp4 + 4 * sc), iy, bp4, 24 * sc, "Whiskey", false, col_amber, theme.font_label)) {
                    ui_tint_ = {0.82f, 0.38f, 0.08f}; ui_liquid_abs_ = 1.25f; ui_liquid_ior_ = 1.356f;
                }
                if (btn(ix + (bp4 + 4 * sc) * 2, iy, bp4, 24 * sc, "Wine", false, col_rose, theme.font_label)) {
                    ui_tint_ = {0.58f, 0.05f, 0.09f}; ui_liquid_abs_ = 1.75f; ui_liquid_ior_ = 1.340f;
                }
                if (btn(ix + (bp4 + 4 * sc) * 3, iy, bp4, 24 * sc, "Emerald", false, col_green, theme.font_label)) {
                    ui_tint_ = {0.26f, 0.86f, 0.34f}; ui_liquid_abs_ = 1.10f; ui_liquid_ior_ = 1.338f;
                }
                iy += 30 * sc;

                slider(6500, ix, iy, iw, sh_row, "Pour Tilt (Bottle -> Cup)", ui_pour_tilt_, 0.0f, 1.0f, col_amber, "%.2f");
                iy += sh_row + 6 * sc;
                slider(6501, ix, iy, iw, sh_row, "Bottle Fill (ml)", liquid_cfg_.fill, 0.0f, 1.0f, col_amber, "%.2f");
                liquid_sim_.config().fill = liquid_cfg_.fill;
                iy += sh_row + 6 * sc;
                slider(6502, ix, iy, iw, sh_row, "Glass IOR", ui_glass_ior_, 1.02f, 2.20f, col_accent, "%.3f");
                iy += sh_row + 6 * sc;
                slider(6503, ix, iy, iw, sh_row, "Liquid IOR", ui_liquid_ior_, 1.02f, 1.80f, col_accent, "%.3f");
                iy += sh_row + 6 * sc;
                slider(6504, ix, iy, iw, sh_row, "Drink Density", ui_liquid_abs_, 0.0f, 4.0f, col_green, "%.2f");
                iy += sh_row + 6 * sc;
                slider(6505, ix, iy, iw, sh_row, "Glass Green Edge", ui_glass_abs_, 0.0f, 4.0f, col_green, "%.2f");
                iy += sh_row + 6 * sc;
                slider(6506, ix, iy, iw, sh_row, "Glass Roughness", ui_glass_rough_, 0.004f, 0.30f, col_accent, "%.3f");
                iy += sh_row + 6 * sc;
                slider(6507, ix, iy, iw, sh_row, "Dispersion", ui_glass_disp_, 0.0f, 1.0f, col_rose, "%.2f");
                iy += sh_row + 6 * sc;
                slider(6508, ix, iy, iw, sh_row, "Bubble Density", ui_bubbles_, 0.0f, 1.0f, col_green, "%.2f");
                iy += sh_row + 6 * sc;
                slider(6509, ix, iy, iw, sh_row, "Ice Frost", ui_ice_frost_, 0.0f, 1.0f, col_accent, "%.2f");
                iy += sh_row + 6 * sc;
                slider(6510, ix, iy, iw, sh_row, "Damping (viscosity)", ui_damping_, 0.010f, 0.200f, col_amber, "%.3f");
                iy += sh_row + 6 * sc;
                slider(6511, ix, iy, iw, sh_row, "Wave Amplitude", ui_wave_amp_, 0.0f, 2.0f, col_accent, "%.2f");
                iy += sh_row + 8 * sc;
                ui.text(ix, iy, "Drink Tint (Transmitted)", theme.font_label * sc, col_muted);
                iy += 18 * sc;
                const f32 s3_gap_g = 6 * sc;
                const f32 s3_w_g = (iw - s3_gap_g * 2.0f) / 3.0f;
                slider(6512, ix,                      iy, s3_w_g, sh_row, "TR", ui_tint_.x, 0.0f, 1.0f, cx_col, "%.2f");
                slider(6513, ix + (s3_w_g + s3_gap_g),   iy, s3_w_g, sh_row, "TG", ui_tint_.y, 0.0f, 1.0f, cy_col, "%.2f");
                slider(6514, ix + (s3_w_g + s3_gap_g)*2, iy, s3_w_g, sh_row, "TB", ui_tint_.z, 0.0f, 1.0f, cz_col, "%.2f");
                iy += sh_row + 10 * sc;

                const f32 b2 = (iw - 8 * sc) * 0.5f;
                if (btn(ix, iy, b2, 28 * sc, liquid_sim_.cork_out() ? "Re-cork" : "Uncork",
                        liquid_sim_.cork_out(), col_amber, theme.font_label)) {
                    liquid_sim_.set_cork_out(!liquid_sim_.cork_out());
                    play_spatial_ping(ent.position, 0.8f);
                }
                if (cta(ix + b2 + 8 * sc, iy, b2, 28 * sc, "Shake", col_accent, theme.font_label)) {
                    liquid_sim_.shake(2.2f);
                    play_spatial_ping(ent.position, 1.1f);
                }
                iy += 34 * sc;
                if (btn(ix, iy, b2, 26 * sc, "Knock", false, col_green, theme.font_label)) {
                    liquid_sim_.knock(1.0f);
                    play_spatial_ping(ent.position, 0.5f);
                }
                if (btn(ix + b2 + 8 * sc, iy, b2, 26 * sc, "Refill", false, col_green, theme.font_label)) {
                    liquid_cfg_.fill = 0.62f;
                    liquid_sim_.config().fill = 0.62f;
                    ui_pour_tilt_ = 0.0f;
                }
                iy += 32 * sc;
                const f32 b3 = (iw - 12 * sc) / 3.0f;
                if (btn(ix, iy, b3, 26 * sc, "No Ice", liquid_sim_.ice().empty(), col_muted, theme.font_label))
                    ensure_bottle_ice(world, 0);
                if (btn(ix + b3 + 6 * sc, iy, b3, 26 * sc, "1 ICE", liquid_sim_.ice().size() == 1, col_accent, theme.font_label))
                    ensure_bottle_ice(world, 1);
                if (btn(ix + (b3 + 6 * sc) * 2, iy, b3, 26 * sc, "3 ICE", liquid_sim_.ice().size() == 3, col_accent, theme.font_label))
                    ensure_bottle_ice(world, 3);
                iy += 32 * sc;
                if (btn(ix, iy, b2, 26 * sc, "Empty Cup", false, col_muted, theme.font_label)) {
                    cup_fill_ = 0.0f;
                }
                if (btn(ix + b2 + 8 * sc, iy, b2, 26 * sc, "Reset Liquid", false, col_amber, theme.font_label)) {
                    const u32 n = static_cast<u32>(liquid_sim_.ice().size());
                    liquid_sim_.reset(liquid_cfg_);
                    liquid_sim_.set_ice_count(n);
                    ui_pour_tilt_ = 0.0f;
                    cup_fill_ = 0.28f;
                }
                iy += 32 * sc;
            } else if (std::find(strike_sections_.begin(), strike_sections_.end(), selected) != strike_sections_.end() ||
                       std::find(destructible_shards_.begin(), destructible_shards_.end(), selected) != destructible_shards_.end()) {
                // ---- NOVA PRISM DISTRICT STRIKE | RBD MISSILE & 3D AUDIO INSPECTOR
                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "District Strike  |  RBD + 3D Audio", theme.font_body * sc, col_rose);
                iy += 22 * sc;
                const usize awake_tot = fracture_sys_.stats().clusters;
                ui.rect_rounded(ix, iy, iw, 28 * sc, 6 * sc, col_card, col_border, 1.0f);
                ui.text(ix + 10 * sc, iy + 6 * sc,
                        destructible_shattered_
                            ? std::format("STRUCK | {} Shards | {} Awake | Audio {}",
                                          destructible_shards_.size(), awake_tot, audio_out_.is_ready() ? "ON" : "OFF")
                            : std::format("READY | {} | Audio {}",
                                          strike_scene_mode_ == 0 ? "4-Story Tower" : "Rock Pillar",
                                          audio_out_.is_ready() ? "ON" : "OFF"),
                        theme.font_label * sc, col_text);
                iy += 34 * sc;

                // Scene selector: 4-Story District Building vs Canyon Rock Pillar
                const f32 b2 = (iw - 8 * sc) * 0.5f;
                if (btn(ix, iy, b2, 26 * sc, "4-Storey Tower", strike_scene_mode_ == 0, col_accent, theme.font_label)) {
                    strike_scene_mode_ = 0;
                    spawn_destructible_block(world, strike_origin_);
                }
                if (btn(ix + b2 + 8 * sc, iy, b2, 26 * sc, "Rock Pillar", strike_scene_mode_ == 1, col_amber, theme.font_label)) {
                    strike_scene_mode_ = 1;
                    spawn_destructible_block(world, strike_origin_);
                }
                iy += 32 * sc;

                // Toggles: Slow-Mo | Shake | 3D Audio
                const f32 b3 = (iw - 12 * sc) / 3.0f;
                if (btn(ix, iy, b3, 24 * sc, "Slow-mo", strike_slowmo_, col_accent, theme.font_label)) strike_slowmo_ = !strike_slowmo_;
                if (btn(ix + b3 + 6 * sc, iy, b3, 24 * sc, "Shake", strike_shake_, col_amber, theme.font_label)) strike_shake_ = !strike_shake_;
                if (btn(ix + (b3 + 6 * sc) * 2, iy, b3, 24 * sc, "3D SFX", sfx_enabled_, col_green, theme.font_label)) sfx_enabled_ = !sfx_enabled_;
                iy += 30 * sc;

                slider(6601, ix, iy, iw, sh_row, "Rocket Speed", strike_rocket_speed_, 0.4f, 2.2f, col_accent, "%.2f");
                iy += sh_row + 6 * sc;
                slider(6602, ix, iy, iw, sh_row, "Destruction Power", strike_power_, 0.5f, 2.2f, col_rose, "%.2f");
                iy += sh_row + 6 * sc;
                f32 cells_f = static_cast<f32>(strike_cell_count_);
                if (slider(6603, ix, iy, iw, sh_row, "Shards / Section", cells_f, 8.0f, 36.0f, col_amber, "%.0f"))
                    strike_cell_count_ = static_cast<u32>(std::lround(cells_f));
                iy += sh_row + 6 * sc;
                slider(6604, ix, iy, iw, sh_row, "SFX Volume (3D Audio)", sfx_master_vol_, 0.0f, 1.5f, col_green, "%.2f");
                iy += sh_row + 10 * sc;

                // Warhead preset (ExplosionSystem): High Explosive | Ground Impact | Buried Charge
                if (btn(ix, iy, b3, 24 * sc, "High Exp", explosion_preset_ == physics::ExplosionPreset::HighExplosive, col_rose, theme.font_label))
                    explosion_preset_ = physics::ExplosionPreset::HighExplosive;
                if (btn(ix + b3 + 6 * sc, iy, b3, 24 * sc, "Ground", explosion_preset_ == physics::ExplosionPreset::GroundImpact, col_amber, theme.font_label))
                    explosion_preset_ = physics::ExplosionPreset::GroundImpact;
                if (btn(ix + (b3 + 6 * sc) * 2, iy, b3, 24 * sc, "Buried", explosion_preset_ == physics::ExplosionPreset::BuriedCharge, col_accent, theme.font_label))
                    explosion_preset_ = physics::ExplosionPreset::BuriedCharge;
                iy += 30 * sc;

                if (cta(ix, iy, b2, 32 * sc, "Launch Missile", col_rose, theme.font_label)) {
                    launch_missile_strike(world);
                }
                if (cta(ix + b2 + 8 * sc, iy, b2, 32 * sc, "Air Raid (6x)", col_amber, theme.font_label)) {
                    strike_air_raid_active_ = true;
                    // Raid the district (centre of the destructible buildings) when there is one, otherwise the ground ahead of the camera.
                    Vec3 raid_c{0.0f, destructible_ground_y_ + 0.05f, -13.5f};
                    if (!strike_section_defs_.empty()) {
                        Vec3 acc{0.0f, 0.0f, 0.0f};
                        for (const auto& sd : strike_section_defs_) acc = acc + sd.center_offset;
                        acc = acc * (1.0f / static_cast<f32>(strike_section_defs_.size()));
                        raid_c = {acc.x, destructible_ground_y_ + 0.05f, acc.z};
                    } else {
                        const Vec3 f = math::normalize(cam.target - cam.position);
                        raid_c = {cam.position.x + f.x * 25.0f, destructible_ground_y_ + 0.05f, cam.position.z + f.z * 25.0f};
                    }
                    explosion_sys_.schedule_air_raid(raid_c, 6, 18.0f, 0.55f,
                                                     static_cast<std::uint64_t>(0xA1B2C3ull + destructible_shards_.size()));
                    play_missile_whistle(raid_c + Vec3{0.0f, 6.0f, 0.0f});
                    toast("Air raid: 6 staggered bombs inbound across the district");
                }
                iy += 38 * sc;
                if (btn(ix, iy, b2, 26 * sc, "Instant Detonate", false, col_amber, theme.font_label)) {
                    explode_destructible(world);
                }
                if (btn(ix + b2 + 8 * sc, iy, b2, 26 * sc, "Reset Structure", false, col_green, theme.font_label)) {
                    reset_destructible(world);
                }
                iy += 32 * sc;
            } else {
                // ---- PRO TERRAIN SCULPT & PAINT STUDIO (when a Terrain entity is selected!)
                if (ent.kind == EntityKind::Terrain) {
                    TerrainRuntime* tr = ensure_terrain_runtime(world, ent);
                    ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                    iy += 12 * sc;
                    ui.text(ix, iy, "Terrain Sculpt & Paint Pro", theme.font_title * sc, renderer::kNovaStudioTheme.positive_text);
                    iy += 22 * sc;

                    // Big primary toggle: Activate / Exit Live 3D Brush Sculpting
                    const bool sc_on = terrain_sculpt_.active;
                    if (btn(ix, iy, iw, 32 * sc,
                            sc_on ? "SCULPT MODE: ACTIVE  [Click / Esc to Exit]" : "START 3D BRUSH SCULPT & PAINT",
                            sc_on, sc_on ? col_green : col_accent, theme.font_title)) {
                        terrain_sculpt_.active = !terrain_sculpt_.active;
                        terrain_sculpt_.stroke_active = false;
                        terrain_sculpt_.ramp_dragging = false;
                        if (terrain_sculpt_.active) {
                            mesh_edit.active = false;
                            pose_ui_.active = false;
                            toast("Terrain Sculpt Mode ON — LMB Sculpt, Shift Invert/Smooth, -/= Size");
                        } else {
                            toast("Exited Terrain Sculpt Mode");
                        }
                    }
                    iy += 38 * sc;

                    // 3x3 Pro Brush Selector Grid (9 Brushes!)
                    ui.text(ix, iy, "Brushes (LMB Sculpt  |  Shift Invert / Smooth)", theme.font_caption * sc, col_muted);
                    iy += 16 * sc;
                    const f32 b3_w = (iw - 12 * sc) / 3.0f;
                    const f32 b3_h = 26 * sc;
                    const world::TerrainBrushKind b_grid[9] = {
                        world::TerrainBrushKind::Raise,   world::TerrainBrushKind::Lower,   world::TerrainBrushKind::Smooth,
                        world::TerrainBrushKind::Flatten, world::TerrainBrushKind::Terrace, world::TerrainBrushKind::Noise,
                        world::TerrainBrushKind::Erode,   world::TerrainBrushKind::Paint,   world::TerrainBrushKind::Ramp,
                    };
                    const Vec4 b_cols[9] = {
                        col_green,  Vec4{0.92f, 0.34f, 0.32f, 1.0f},   col_accent,
                        col_amber,  col_amber, Vec4{0.72f, 0.44f, 0.96f, 1.0f},
                        Vec4{0.92f, 0.50f, 0.24f, 1.0f}, col_green, col_amber,
                    };
                    for (int row = 0; row < 3; ++row) {
                        for (int col = 0; col < 3; ++col) {
                            const int bi = row * 3 + col;
                            const bool is_cur = (terrain_sculpt_.brush.kind == b_grid[bi]);
                            if (btn(ix + static_cast<f32>(col) * (b3_w + 6 * sc), iy, b3_w, b3_h,
                                    world::TerrainHeightfield::brush_name(b_grid[bi]), is_cur, b_cols[bi], theme.font_label)) {
                                terrain_sculpt_.brush.kind = b_grid[bi];
                                if (!terrain_sculpt_.active) terrain_sculpt_.active = true;
                            }
                        }
                        iy += b3_h + 5 * sc;
                    }
                    iy += 4 * sc;

                    // Paint Layer Swatches (when Paint brush is selected)
                    if (terrain_sculpt_.brush.kind == world::TerrainBrushKind::Paint) {
                        ui.text(ix, iy, "Paint Biome Layer", theme.font_caption * sc, col_muted);
                        iy += 16 * sc;
                        const f32 l4_w = (iw - 18 * sc) / 4.0f;
                        const world::TerrainLayer layers[4] = {
                            world::TerrainLayer::Grass, world::TerrainLayer::Dirt,
                            world::TerrainLayer::Rock,  world::TerrainLayer::Snow,
                        };
                        const Vec4 l_cols[4] = {
                            Vec4{0.24f, 0.68f, 0.22f, 1.0f}, Vec4{0.66f, 0.44f, 0.24f, 1.0f},
                            Vec4{0.48f, 0.52f, 0.58f, 1.0f}, Vec4{0.82f, 0.88f, 0.96f, 1.0f},
                        };
                        for (int li = 0; li < 4; ++li) {
                            const bool cur_l = (terrain_sculpt_.brush.paint_layer == layers[li]);
                            if (btn(ix + static_cast<f32>(li) * (l4_w + 6 * sc), iy, l4_w, 26 * sc,
                                    world::TerrainHeightfield::layer_name(layers[li]), cur_l, l_cols[li], theme.font_label)) {
                                terrain_sculpt_.brush.paint_layer = layers[li];
                                if (ent.terrain->shader_mode != world::TerrainShaderMode::PaintedBiome) {
                                    ent.terrain->shader_mode = world::TerrainShaderMode::PaintedBiome;
                                    ent.terrain->alpine_shader = true;
                                    rebuild_terrain_mesh(world, ent, false);
                                }
                            }
                        }
                        iy += 32 * sc;
                    }

                    // Falloff Profile Selector (5 Curves)
                    if (terrain_sculpt_.brush.kind != world::TerrainBrushKind::Ramp) {
                        ui.text(ix, iy, "Brush Falloff Profile", theme.font_caption * sc, col_muted);
                        iy += 16 * sc;
                        const f32 f5_w = (iw - 16 * sc) / 5.0f;
                        for (int fi = 0; fi < 5; ++fi) {
                            const auto fc = static_cast<world::TerrainFalloff>(fi);
                            const bool cur_f = (terrain_sculpt_.brush.falloff == fc);
                            if (btn(ix + static_cast<f32>(fi) * (f5_w + 4 * sc), iy, f5_w, 24 * sc,
                                    world::TerrainHeightfield::falloff_name(fc), cur_f, col_accent, theme.font_caption)) {
                                terrain_sculpt_.brush.falloff = fc;
                            }
                        }
                        iy += 30 * sc;
                    }

                    // Core Brush Sliders
                    if (terrain_sculpt_.brush.kind == world::TerrainBrushKind::Ramp) {
                        slider(7010, ix, iy, iw, sh_row, "Ramp Half-Width", terrain_sculpt_.brush.ramp_width, 1.5f, 18.0f, col_amber, "%.1fm");
                        iy += sh_row + 6 * sc;
                        slider(7011, ix, iy, iw, sh_row, "Ramp Blend", terrain_sculpt_.brush.strength, 0.15f, 1.0f, col_amber, "%.2f");
                        iy += sh_row + 6 * sc;
                        if (btn(ix, iy, iw, 24 * sc,
                                terrain_sculpt_.brush.ramp_paint_dirt ? "Auto-Paint Dirt Road: ON" : "Auto-Paint Dirt Road: OFF",
                                terrain_sculpt_.brush.ramp_paint_dirt, col_amber, theme.font_caption)) {
                            terrain_sculpt_.brush.ramp_paint_dirt = !terrain_sculpt_.brush.ramp_paint_dirt;
                        }
                        iy += 30 * sc;
                    } else {
                        slider(7010, ix, iy, iw, sh_row, "Brush Radius  [- / =]", terrain_sculpt_.brush.radius, 1.0f, 45.0f, col_green, "%.1fm");
                        iy += sh_row + 6 * sc;
                        slider(7011, ix, iy, iw, sh_row, "Brush Strength", terrain_sculpt_.brush.strength, 0.05f, 2.0f, col_green, "%.2f");
                        iy += sh_row + 6 * sc;
                    }

                    // Brush-specific parameters
                    if (terrain_sculpt_.brush.kind == world::TerrainBrushKind::Flatten) {
                        slider(7012, ix, iy, iw, sh_row, "Flatten Target Y (Alt keeps)", terrain_sculpt_.brush.target_height, -20.0f, 60.0f, col_amber, "%.1fm");
                        iy += sh_row + 6 * sc;
                    } else if (terrain_sculpt_.brush.kind == world::TerrainBrushKind::Terrace) {
                        slider(7013, ix, iy, iw, sh_row, "Terrace Step Height", terrain_sculpt_.brush.terrace_step, 0.5f, 8.0f, col_amber, "%.1fm");
                        iy += sh_row + 6 * sc;
                    } else if (terrain_sculpt_.brush.kind == world::TerrainBrushKind::Noise) {
                        slider(7014, ix, iy, iw, sh_row, "Detail Frequency", terrain_sculpt_.brush.noise_freq, 0.04f, 0.50f, col_accent, "%.2f");
                        iy += sh_row + 6 * sc;
                    } else if (terrain_sculpt_.brush.kind == world::TerrainBrushKind::Erode) {
                        slider(7015, ix, iy, iw, sh_row, "Erosion Talus Angle", terrain_sculpt_.brush.erosion_talus, 18.0f, 60.0f, col_amber, "%.0f deg");
                        iy += sh_row + 6 * sc;
                    }

                    if (btn(ix, iy, iw, 24 * sc,
                            terrain_sculpt_.brush.auto_biome_on_sculpt ? "Auto-Biome Coloring While Sculpting: ON" : "Auto-Biome Coloring While Sculpting: OFF",
                            terrain_sculpt_.brush.auto_biome_on_sculpt, col_green, theme.font_caption)) {
                        terrain_sculpt_.brush.auto_biome_on_sculpt = !terrain_sculpt_.brush.auto_biome_on_sculpt;
                    }
                    iy += 30 * sc;

                    // Terrain Stroke Undo / Redo & 1-Click Global Tools
                    const f32 half_w = (iw - 6 * sc) * 0.5f;
                    const std::string undo_lbl = tr ? std::format("Undo Stroke ({})", tr->hf.undo_depth()) : "Undo Stroke";
                    if (btn(ix, iy, half_w, 25 * sc, undo_lbl, false, col_accent, theme.font_caption)) {
                        (void)terrain_sculpt_undo(world, false);
                    }
                    if (btn(ix + half_w + 6 * sc, iy, half_w, 25 * sc, "Redo Stroke", false, col_accent, theme.font_caption)) {
                        (void)terrain_sculpt_undo(world, true);
                    }
                    iy += 31 * sc;

                    if (btn(ix, iy, half_w, 26 * sc, "Auto-Biome Paint", false, col_green, theme.font_caption) && tr) {
                        tr->hf.push_undo();
                        tr->hf.auto_paint_biomes(terrain_sculpt_.snow_line_ratio);
                        rebuild_terrain_mesh(world, ent, false);
                        scene_dirty = true;
                        toast("Applied Auto-Biome Slope & Height Paint");
                    }
                    if (btn(ix + half_w + 6 * sc, iy, half_w, 26 * sc, "Thermal Erode 8x", false, col_amber, theme.font_caption) && tr) {
                        tr->hf.apply_global_erosion(8u, terrain_sculpt_.brush.erosion_talus, 0.35f);
                        rebuild_terrain_mesh(world, ent, false);
                        world.invalidate_contact_ao();
                        scene_dirty = true;
                        toast("Applied 8-Pass Thermal Erosion");
                    }
                    iy += 32 * sc;

                    slider(7016, ix, iy, iw, sh_row, "Snow Line Altitude", terrain_sculpt_.snow_line_ratio, 0.35f, 0.92f, col_accent, "%.2f");
                    iy += sh_row + 8 * sc;

                    // Resolution Switcher (Lossless Resampling!)
                    ui.text(ix, iy, "Heightfield Resolution (Preserves Sculpt)", theme.font_caption * sc, col_muted);
                    iy += 16 * sc;
                    const u32 res_opts[3] = {65u, 129u, 193u};
                    const char* res_lbls[3] = {"65 Fast", "129 High", "193 Ultra"};
                    for (int ri = 0; ri < 3; ++ri) {
                        const bool cur_r = (tr && tr->hf.grid() == res_opts[ri]);
                        if (btn(ix + static_cast<f32>(ri) * (b3_w + 6 * sc), iy, b3_w, 24 * sc,
                                res_lbls[ri], cur_r, col_accent, theme.font_caption) && tr && !cur_r) {
                            tr->hf.resize_grid(res_opts[ri]);
                            ent.terrain->grid = res_opts[ri];
                            rebuild_terrain_mesh(world, ent, true);
                            world.invalidate_contact_ao();
                            scene_dirty = true;
                            toast(std::format("Terrain resampled to {}x{}", res_opts[ri], res_opts[ri]));
                        }
                    }
                    iy += 31 * sc;

                    // 6 Procedural Generators (2x3 Grid)
                    ui.text(ix, iy, "Procedural Generators (Replaces Heightfield)", theme.font_caption * sc, col_muted);
                    iy += 16 * sc;
                    bool rebuild = false;
                    const world::TerrainPreset p_grid[6] = {
                        world::TerrainPreset::Alpine, world::TerrainPreset::Hills, world::TerrainPreset::Canyon,
                        world::TerrainPreset::Island, world::TerrainPreset::Dunes, world::TerrainPreset::Flat,
                    };
                    const Vec4 p_cols[6] = {col_green, col_accent, col_amber, col_accent, col_amber, col_muted};
                    for (int row = 0; row < 2; ++row) {
                        for (int col = 0; col < 3; ++col) {
                            const int pi = row * 3 + col;
                            const bool is_p = (ent.terrain->preset == p_grid[pi]);
                            if (btn(ix + static_cast<f32>(col) * (b3_w + 6 * sc), iy, b3_w, 25 * sc,
                                    world::TerrainHeightfield::preset_name(p_grid[pi]), is_p, p_cols[pi], theme.font_label)) {
                                ent.terrain->preset = p_grid[pi];
                                if (p_grid[pi] == world::TerrainPreset::Alpine) { ent.terrain->amp = 22.0f; ent.terrain->freq = 0.035f; }
                                else if (p_grid[pi] == world::TerrainPreset::Hills) { ent.terrain->amp = 10.0f; ent.terrain->freq = 0.024f; }
                                else if (p_grid[pi] == world::TerrainPreset::Canyon) { ent.terrain->amp = 26.0f; ent.terrain->freq = 0.044f; }
                                else if (p_grid[pi] == world::TerrainPreset::Island) { ent.terrain->amp = 24.0f; ent.terrain->freq = 0.034f; }
                                else if (p_grid[pi] == world::TerrainPreset::Dunes) { ent.terrain->amp = 12.0f; ent.terrain->freq = 0.028f; }
                                else { ent.terrain->amp = 0.0f; }
                                rebuild = true;
                            }
                        }
                        iy += 30 * sc;
                    }

                    rebuild |= slider(7001, ix, iy, iw, sh_row, "Generator Height", ent.terrain->amp,  0.0f, 40.0f, col_green, "%.1fm");
                    iy += sh_row + 6 * sc;
                    rebuild |= slider(7002, ix, iy, iw, sh_row, "Generator Frequency", ent.terrain->freq, 0.012f, 0.070f, col_green, "%.3f");
                    iy += sh_row + 6 * sc;
                    rebuild |= slider(7003, ix, iy, iw, sh_row, "Generator Seed",    ent.terrain->seed, 1.0f, 200.0f, col_accent, "%.0f");
                    iy += sh_row + 8 * sc;

                    // 3-Way Terrain Shader Selector
                    const char* sh_lbls[3] = {"Painted Biome", "World Alpine", "PBR Texture"};
                    for (int si = 0; si < 3; ++si) {
                        const auto sm = static_cast<world::TerrainShaderMode>(si);
                        const bool cur_s = (ent.terrain->shader_mode == sm);
                        if (btn(ix + static_cast<f32>(si) * (b3_w + 6 * sc), iy, b3_w, 25 * sc,
                                sh_lbls[si], cur_s, col_green, theme.font_caption) && !cur_s) {
                            ent.terrain->shader_mode = sm;
                            ent.terrain->alpine_shader = (sm != world::TerrainShaderMode::PbrMaterial);
                            rebuild_terrain_mesh(world, ent, false);
                            scene_dirty = true;
                        }
                    }
                    iy += 32 * sc;

                    if (rebuild && tr) {
                        tr->hf.push_undo();
                        tr->hf.generate_preset(ent.terrain->preset, ent.terrain->amp, ent.terrain->freq, ent.terrain->seed);
                        rebuild_terrain_mesh(world, ent, false);
                        world.invalidate_contact_ao();
                        scene_dirty = true;
                    }

                    if (tr && !tr->hf.empty()) {
                        const std::string stats = std::format("{}x{}  |  {} tris  |  Y: {:.1f}m .. {:.1f}m",
                                                              tr->hf.grid(), tr->hf.grid(), tr->hf.triangle_count(),
                                                              tr->hf.min_height(), tr->hf.max_height());
                        ui.text(ix, iy, stats, theme.font_caption * sc, col_muted);
                        iy += 18 * sc;
                    }
                }

                // ---- MATERIAL & UV (collapsed by default; meshes only)
                uictx.y = iy;
                const bool show_mat_uv = mesh_like_sel &&
                    uictx.collapsing_section("Material & UV", renderer::UiIcon::Material, sec_obj_uv_, col_accent);
                iy = uictx.y;
                if (show_mat_uv) {
                // ---- LIVE UV & TEXTURE EDITOR
                ui.text(ix, iy, "UV & Texture", theme.font_label * sc, col_muted);
                iy += 20 * sc;

                const f32 s2_w = (iw - 8 * sc) * 0.5f;
                slider(3001, ix,              iy, s2_w, sh_row, "Tile U", ent.uv_tile.x,   0.15f, 8.0f, col_accent, "%.2f");
                slider(3002, ix + s2_w + 8*sc,iy, s2_w, sh_row, "Tile V", ent.uv_tile.y,   0.15f, 8.0f, col_accent, "%.2f");
                iy += sh_row + 6 * sc;
                slider(3003, ix,              iy, s2_w, sh_row, "Off U",  ent.uv_offset.x, -4.0f, 4.0f, col_accent, "%.2f");
                slider(3004, ix + s2_w + 8*sc,iy, s2_w, sh_row, "Off V",  ent.uv_offset.y, -4.0f, 4.0f, col_accent, "%.2f");
                iy += sh_row + 6 * sc;
                slider(3005, ix, iy, iw, sh_row, "UV Rotation (deg)", ent.uv_rotation_deg, -180.0f, 180.0f, col_accent, "%.1f");
                iy += sh_row + 7 * sc;

                if (btn(ix, iy, iw, 28 * sc, ent.world_lock_uv ? "World-Lock UV: On" : "World-Lock UV: Off",
                        ent.world_lock_uv, col_green, theme.font_body)) {
                    ent.world_lock_uv = !ent.world_lock_uv;
                    scene_dirty = true;
                }
                iy += 36 * sc;

                // ---- NOVA PRISM PBR MATERIAL & MICRO-GEO CONTROLS (Fully scrollable - NEVER truncated!)
                if (prop_matches("pbr material pom normal roughness occlusion ao tint paint limestone")) {
                    ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                    iy += 10 * sc;
                    ui.text(ix, iy, "Parallax Occlusion (POM)", theme.font_body * sc, col_text);
                    iy += 22 * sc;
                    if (btn(ix, iy, iw, 26 * sc, "Open Visual PBR Material Graph", win_mat_graph_.open,
                            theme.domain_camera, theme.font_label)) {
                        open_material_graph_for_selected(&world);
                    }
                    iy += 32 * sc;
                    if (ent.poly_mesh.has_value() &&
                        btn(ix, iy, iw, 26 * sc, "Apply World Grid Material", false, col_accent, theme.font_label)) {
                        push_undo();
                        apply_world_grid(world, ent);
                    }
                    if (ent.poly_mesh.has_value()) iy += 32 * sc;

                    slider(4001, ix, iy, iw, sh_row, "PRISM Steep POM Depth", ent.pom_depth, 0.0f, 0.075f, col_green, "%.3f");
                    iy += sh_row + 7 * sc;

                    // Resolve target material(s): supports BOTH single-material meshes AND multi-slice VGeo GLB assets!
                    std::vector<renderer::MaterialId> vgeo_smats;
                    if (ent.vgeo.valid()) {
                        vgeo_smats = world.vgeo_slice_materials(ent.vgeo);
                        if (inspector_vgeo_slice_ >= static_cast<int>(vgeo_smats.size())) {
                            inspector_vgeo_slice_ = -1;
                        }
                    } else {
                        inspector_vgeo_slice_ = -1;
                    }
                    if (vgeo_smats.size() > 1u) {
                        const f32 nav_w = 24.0f * sc;
                        const f32 all_w = 42.0f * sc;
                        const f32 lbl_w = std::max(60.0f * sc, iw - nav_w * 2.0f - all_w - 12.0f * sc);
                        const int n_sl = static_cast<int>(vgeo_smats.size());
                        if (btn(ix, iy, all_w, 22 * sc, "All", inspector_vgeo_slice_ < 0, col_accent, theme.font_caption)) {
                            inspector_vgeo_slice_ = -1;
                        }
                        if (btn(ix + all_w + 4 * sc, iy, nav_w, 22 * sc, "<", false, col_muted, theme.font_caption)) {
                            inspector_vgeo_slice_ = (inspector_vgeo_slice_ <= 0) ? (n_sl - 1) : (inspector_vgeo_slice_ - 1);
                        }
                        std::string sl_lbl = std::format("All ({} mats)", n_sl);
                        if (inspector_vgeo_slice_ >= 0 && inspector_vgeo_slice_ < n_sl) {
                            const usize si = static_cast<usize>(inspector_vgeo_slice_);
                            const std::string nm = (si < ent.vgeo_layer_names.size() && !ent.vgeo_layer_names[si].empty())
                                                       ? ent.vgeo_layer_names[si]
                                                       : std::format("Mat #{}", inspector_vgeo_slice_);
                            sl_lbl = std::format("[{}/{}] {}", inspector_vgeo_slice_ + 1, n_sl, nm);
                        }
                        ui.rect_rounded(ix + all_w + nav_w + 8 * sc, iy, lbl_w, 22 * sc, 4 * sc, col_card, col_border, 1.0f * sc);
                        ui.text(ix + all_w + nav_w + 13 * sc, iy + 5 * sc,
                                renderer::ui_fit_label(ui, sl_lbl, theme.font_caption * sc, lbl_w - 10 * sc),
                                theme.font_caption * sc, col_text);
                        if (btn(ix + iw - nav_w, iy, nav_w, 22 * sc, ">", false, col_muted, theme.font_caption)) {
                            inspector_vgeo_slice_ = (inspector_vgeo_slice_ + 1 >= n_sl) ? 0 : (inspector_vgeo_slice_ + 1);
                        }
                        iy += 28 * sc;
                    }

                    const renderer::MaterialId active_mid = [&]() -> renderer::MaterialId {
                        if (!vgeo_smats.empty()) {
                            const usize si = (inspector_vgeo_slice_ >= 0 && static_cast<usize>(inspector_vgeo_slice_) < vgeo_smats.size())
                                                 ? static_cast<usize>(inspector_vgeo_slice_)
                                                 : 0u;
                            return vgeo_smats[si];
                        }
                        return ent.material;
                    }();

                    if (const auto* mat_ptr = world.get_material(active_mid)) {
                        renderer::PbrMaterial mat = *mat_ptr;
                        bool m_changed = false;
                        bool weather_only_changed = false;

                        if (ent.kind != EntityKind::Terrain) {
                            const f32 pv_h = 54 * sc;
                            const f32 pv_w = (iw - 8 * sc) * 0.5f;
                            ui.rect_rounded(ix, iy, pv_w, pv_h, 6 * sc, col_card, col_border, 1.2f * sc);
                            ui.textured_rect(ix + 4 * sc, iy + 4 * sc, pv_w - 8 * sc, pv_h - 8 * sc, mat.base_color);
                            ui.rect_rounded(ix + pv_w + 8 * sc, iy, pv_w, pv_h, 6 * sc, col_card, col_border, 1.2f * sc);
                            ui.textured_rect(ix + pv_w + 12 * sc, iy + 4 * sc, pv_w - 8 * sc, pv_h - 8 * sc, mat.normal);
                            iy += pv_h + 8 * sc;
                        }

                        m_changed |= slider(4002, ix, iy, iw, sh_row, "Normal Strength", mat.normal_scale,       0.0f, 2.5f, col_accent, "%.2f");
                        iy += sh_row + 6 * sc;
                        m_changed |= slider(4003, ix, iy, iw, sh_row, "Roughness Mult",  mat.roughness,          0.05f, 1.60f, col_accent, "%.2f");
                        iy += sh_row + 6 * sc;
                        m_changed |= slider(4004, ix, iy, iw, sh_row, "Occlusion / AO",  mat.occlusion_strength, 0.0f, 1.0f, col_accent, "%.2f");
                        iy += sh_row + 6 * sc;
                        m_changed |= slider(4005, ix,                    iy, s3_w, sh_row, "R", mat.base_color_factor.x, 0.2f, 1.4f, cx_col, "%.2f");
                        m_changed |= slider(4006, ix + (s3_w + s3_gap),  iy, s3_w, sh_row, "G", mat.base_color_factor.y, 0.2f, 1.4f, cy_col, "%.2f");
                        m_changed |= slider(4007, ix + (s3_w + s3_gap)*2,iy, s3_w, sh_row, "B", mat.base_color_factor.z, 0.2f, 1.4f, cz_col, "%.2f");
                        iy += sh_row + 8 * sc;

                        // ---- GPU WORLD-SPACE SMART WEATHERING (0 MB VRAM: Anti-Tiling, Edge Wear, Rain Streaks, Dirt, Wet Gloss)
                        ui.text(ix, iy, "Smart Weathering (GPU)", theme.font_label * sc, col_amber);
                        iy += 18 * sc;
                        {
                            const f32 wp_w = (iw - 12 * sc) / 4.0f;
                            const bool p0 = (mat.weathering <= 0.01f && mat.wet_gloss <= 0.01f);
                            const bool p1 = (std::abs(mat.weathering - 0.45f) < 0.08f && mat.wet_gloss < 0.25f);
                            const bool p2 = (std::abs(mat.weathering - 1.00f) < 0.12f && mat.wet_gloss < 0.45f);
                            const bool p3 = (mat.weathering >= 0.70f && mat.wet_gloss >= 0.50f);
                            if (btn(ix,                    iy, wp_w, 22 * sc, "Off",       p0, col_muted,  theme.font_caption)) { mat.weathering = 0.00f; mat.wet_gloss = 0.00f; weather_only_changed = true; }
                            if (btn(ix + (wp_w + 4 * sc),  iy, wp_w, 22 * sc, "Subtle",    p1, col_amber,  theme.font_caption)) { mat.weathering = 0.45f; mat.wet_gloss = 0.12f; weather_only_changed = true; }
                            if (btn(ix + (wp_w + 4 * sc)*2,iy, wp_w, 22 * sc, "Weathered", p2, col_amber,  theme.font_caption)) { mat.weathering = 1.00f; mat.wet_gloss = 0.30f; weather_only_changed = true; }
                            if (btn(ix + (wp_w + 4 * sc)*3,iy, wp_w, 22 * sc, "Wet Stone", p3, col_accent, theme.font_caption)) { mat.weathering = 0.95f; mat.wet_gloss = 0.72f; weather_only_changed = true; }
                            iy += 27 * sc;
                        }
                        weather_only_changed |= slider(4008, ix, iy, iw, sh_row, "Smart Weathering", mat.weathering, 0.0f, 1.50f, col_amber,  "%.2f");
                        iy += sh_row + 6 * sc;
                        weather_only_changed |= slider(4009, ix, iy, iw, sh_row, "Wet Gloss (Top)",  mat.wet_gloss,  0.0f, 1.00f, col_accent, "%.2f");
                        iy += sh_row + 8 * sc;

                        if (m_changed || weather_only_changed) {
                            if (!vgeo_smats.empty() && inspector_vgeo_slice_ < 0) {
                                // Apply to all slices while keeping each slice's own textures & base tint if only weathering changed
                                for (const auto& smid : vgeo_smats) {
                                    if (const auto* sp = world.get_material(smid)) {
                                        renderer::PbrMaterial sm = *sp;
                                        if (m_changed) {
                                            sm.normal_scale = mat.normal_scale;
                                            sm.roughness = mat.roughness;
                                            sm.occlusion_strength = mat.occlusion_strength;
                                            sm.base_color_factor = mat.base_color_factor;
                                        }
                                        sm.weathering = mat.weathering;
                                        sm.wet_gloss = mat.wet_gloss;
                                        world.update_material(smid, sm);
                                    }
                                }
                            } else {
                                world.update_material(active_mid, mat);
                            }
                            scene_dirty = true;
                        }

                        // ---- PROCEDURAL 2K / 4K MICRO-RELIEF & CAVITY ENHANCER
                        {
                            const f32 eb_w = (iw - 6 * sc) * 0.5f;
                            auto run_enhance = [&](u32 res) {
                                const auto t0 = std::chrono::steady_clock::now();
                                int count = 0;
                                if (!vgeo_smats.empty() && inspector_vgeo_slice_ < 0) {
                                    for (usize si = 0; si < vgeo_smats.size(); ++si) {
                                        if (enhance_material_micro_relief(world, vgeo_smats[si], res, ent.source_path, static_cast<int>(si))) ++count;
                                    }
                                } else {
                                    if (enhance_material_micro_relief(world, active_mid, res, ent.source_path, inspector_vgeo_slice_)) ++count;
                                }
                                const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
                                if (count > 0) {
                                    toast(std::format("Enhanced {} material(s) to {}px Micro-Relief & Cavity ({:.0f} ms)", count, res, ms));
                                }
                            };
                            if (btn(ix, iy, eb_w, 25 * sc, "Enhance 2K Relief", false, col_green, theme.font_label)) {
                                run_enhance(2048u);
                            }
                            if (btn(ix + eb_w + 6 * sc, iy, eb_w, 25 * sc, "Enhance 4K Relief", false, col_amber, theme.font_label)) {
                                run_enhance(4096u);
                            }
                            iy += 31 * sc;
                        }
                    }

                    // Procedural Limestone Paver Live Controls (1024 / 2048 / 4096 / New Layout)
                    if (ent.material.valid() && ent.material.id == limestone_paver_mat_.id) {
                        ui.text(ix, iy, "Limestone PBR Generator", theme.font_label * sc, col_amber);
                        iy += 18 * sc;
                        const f32 bw4 = (iw - 15 * sc) / 4.0f;
                        const f32 bh4 = 26 * sc;
                        if (btn(ix, iy, bw4, bh4, "1024", limestone_res_ == 1024u, col_amber, theme.font_label)) {
                            ensure_limestone_paver_material(world, 1024u, limestone_seed_);
                            world.invalidate_contact_ao();
                            toast("Limestone PBR regenerated at 1024 px");
                        }
                        if (btn(ix + (bw4 + 5 * sc), iy, bw4, bh4, "2048", limestone_res_ == 2048u, col_amber, theme.font_label)) {
                            ensure_limestone_paver_material(world, 2048u, limestone_seed_);
                            world.invalidate_contact_ao();
                            toast("Limestone PBR regenerated at 2048 px");
                        }
                        if (btn(ix + (bw4 + 5 * sc) * 2.0f, iy, bw4, bh4, "4096", limestone_res_ == 4096u, col_amber, theme.font_label)) {
                            ensure_limestone_paver_material(world, 4096u, limestone_seed_);
                            world.invalidate_contact_ao();
                            toast("Limestone PBR regenerated at 4096 px");
                        }
                        if (btn(ix + (bw4 + 5 * sc) * 3.0f, iy, bw4, bh4, "NEW", false, col_accent, theme.font_label)) {
                            const f32 next_seed = std::fmod(limestone_seed_ * 1.6180339f + 7.31f, 997.0f) + 1.0f;
                            ensure_limestone_paver_material(world, limestone_res_, next_seed);
                            world.invalidate_contact_ao();
                            toast("Limestone PBR: new slab layout generated");
                        }
                        iy += bh4 + 10 * sc;
                    }

                    // Quick PBR Material Swatches (1-click paint!)
                    {
                        ui.text(ix, iy, "Quick Paint PBR Material", theme.font_label * sc, col_muted);
                        iy += 18 * sc;
                        const f32 sw_w = (iw - 12 * sc) / 3.0f;
                        const f32 sw_h = 26 * sc;
                        for (usize i = 0; i < mat_palette_.size(); ++i) {
                            const f32 sx = ix + static_cast<f32>(i % 3) * (sw_w + 6 * sc);
                            const f32 sy = iy + static_cast<f32>(i / 3) * (sw_h + 5 * sc);
                            if (btn(sx, sy, sw_w, sw_h, mat_palette_[i].first, ent.material.id == mat_palette_[i].second.id, col_amber, theme.font_label)) {
                                push_undo();
                                ent.material = mat_palette_[i].second;
                                if (ent.kind == EntityKind::Terrain) ent.terrain->alpine_shader = false;
                                toast("Painted " + ent.name + " -> " + mat_palette_[i].first);
                            }
                        }
                        iy += static_cast<f32>((mat_palette_.size() + 2) / 3) * (sw_h + 5 * sc) + 8 * sc;
                    }
                }
                } // Material & UV
            }
            } // end if (prop_matches specialized)
            // + one row of margin: sections that end with a row of buttons without advancing `iy` stay reachable.
            uictx.y = std::max(uictx.y, iy + 36.0f * sc);
            uictx.end_scroll();
        } else {
            // Contextual World & Scene Overview (zero wasted empty Inspector space when nothing is selected!)
            iy = scroll_top + 6.0f * sc;
            usize n_lights = 0u, n_pawns = 0u, n_meshes = 0u;
            for (const auto& ce : entities) {
                if (ce.kind == EntityKind::PointLight) ++n_lights;
                else if (ce.kind == EntityKind::PlayerPawn) ++n_pawns;
                else ++n_meshes;
            }
            // 1. Scene Summary Card
            ui.rect_rounded(ix, iy, iw, 82.0f * sc, 7.0f * sc, col_well, col_border, 1.0f * sc);
            ui.text(ix + 10.0f * sc, iy + 8.0f * sc, "Scene Overview", theme.font_caption * sc, theme.accent_text);
            auto kv_row = [&](f32 y, const char* k, const std::string& v, const Vec4& vc) {
                ui.text(ix + 10.0f * sc, y, k, theme.font_caption * sc, col_muted);
                const f32 vw = ui.measure_text(v, theme.font_caption * sc);
                ui.text(ix + iw - vw - 10.0f * sc, y, v, theme.font_caption * sc, vc);
            };
            kv_row(iy + 25.0f * sc, "Objects:", std::format("{} meshes", n_meshes), col_text);
            kv_row(iy + 43.0f * sc, "Lights / Pawns:", std::format("{} lights  |  {} pawns", n_lights, n_pawns), col_amber);
            kv_row(iy + 61.0f * sc, "Ray Tracing:", render_controls.ray_tracing ? "Hardware RT ON" : "Raster Mode",
                   render_controls.ray_tracing ? col_green : col_muted);
            iy += 92.0f * sc;

            // 2. Active Game Pawn Card
            ui.rect_rounded(ix, iy, iw, 84.0f * sc, 7.0f * sc, col_well, col_border, 1.0f * sc);
            ui.text(ix + 10.0f * sc, iy + 8.0f * sc, "Active Game Pawn", theme.font_caption * sc, theme.accent_text);
            kv_row(iy + 25.0f * sc, "Blueprint:", pawn_sys_.pawn_name, col_text);
            const f32 pbw = (iw - 26.0f * sc) * 0.5f;
            const bool is_tps = (pawn_sys_.camera.perspective != gameplay::CameraPerspective::FirstPerson);
            if (btn(ix + 10.0f * sc, iy + 48.0f * sc, pbw, 24.0f * sc, is_tps ? "Mode: TPS [V]" : "Mode: FPS [V]", true, col_accent, theme.font_label)) {
                pawn_sys_.camera.perspective = is_tps ? gameplay::CameraPerspective::FirstPerson : gameplay::CameraPerspective::ThirdPersonRight;
                toast(is_tps ? "Pawn Camera -> First Person (FPS)" : "Pawn Camera -> Third Person (TPS)");
            }
            if (btn(ix + 16.0f * sc + pbw, iy + 48.0f * sc, pbw, 24.0f * sc, "Pawn Studio", false, col_green, theme.font_label)) {
                open_pawn_studio(true);
            }
            iy += 94.0f * sc;

            // 3. Quick Create Grid (2x2)
            ui.text(ix, iy, "Quick Create", theme.font_caption * sc, col_muted);
            iy += 18.0f * sc;
            const f32 qbw = (iw - 6.0f * sc) * 0.5f;
            const Vec3 ahead = cam.position + math::normalize(cam.target - cam.position) * 3.5f;
            if (btn(ix, iy, qbw, 26.0f * sc, "+ Point Light", false, col_amber, theme.font_label)) {
                spawn_point_light(world, {ahead.x, std::max(1.2f, ahead.y), ahead.z});
            }
            if (btn(ix + qbw + 6.0f * sc, iy, qbw, 26.0f * sc, "+ Player Pawn", false, col_green, theme.font_label)) {
                spawn_player_pawn(world, {ahead.x, 0.0f, ahead.z}, 0.0f);
            }
            iy += 32.0f * sc;
            if (btn(ix, iy, qbw, 26.0f * sc, "+ Cine Camera", false, col_violet, theme.font_label)) {
                spawn_cine_camera(world, cam.position, {0.0f, 0.0f, 0.0f});
            }
            if (btn(ix + qbw + 6.0f * sc, iy, qbw, 26.0f * sc, "+ Glass Bottle", false, col_accent, theme.font_label)) {
                spawn_glass_bottle(world, {ahead.x, std::max(0.0f, ahead.y - 0.4f), ahead.z});
            }
            iy += 38.0f * sc;
            ui.text(ix, iy, "Click any object in Scene Hierarchy or", theme.font_caption * sc, col_muted);
            ui.text(ix, iy + 15.0f * sc, "Viewport to inspect its properties.", theme.font_caption * sc, col_muted);
        }

        // Search with zero hits: say so instead of showing an empty panel.
