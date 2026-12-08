    // =========================================================================
    // NOVA STUDIO 1.0 — WP5 FRACTURE AUTHORING, .nfrac BAKER & DEBUG VIEWS
    // Owned by WP5:
    //   - Pick mesh / entity or custom dimensions -> Pattern (Uniform / Clustered /
    //     Radial / Brick / Splinter) -> Preview coloured cells -> Bake / Load .nfrac
    //   - Live 3D Debug Views: Bonds, Damage Heat-Map, Clusters, Sleeping Bodies
    //   - 2000-Piece Benchmark Wall spawner & live FractureSystem telemetry
    // =========================================================================

    enum class FractureDebugView : u8 {
        None = 0,
        Cells = 1,
        Bonds = 2,
        DamageHeatmap = 3,
        Clusters = 4,
        Sleeping = 5,
    };

    static Vec3 fracture_hsv_rgb(f32 h, f32 s, f32 v) noexcept {
        h = std::fmod(std::max(h, 0.0f), 1.0f) * 6.0f;
        const int i = static_cast<int>(std::floor(h));
        const f32 f = h - static_cast<f32>(i);
        const f32 p = v * (1.0f - s);
        const f32 q = v * (1.0f - s * f);
        const f32 t = v * (1.0f - s * (1.0f - f));
        switch (i % 6) {
        case 0: return {v, t, p};
        case 1: return {q, v, p};
        case 2: return {p, v, t};
        case 3: return {p, q, v};
        case 4: return {t, p, v};
        default: return {v, p, q};
        }
    }

    static Vec3 fracture_damage_heatmap(f32 d) noexcept {
        d = std::clamp(d, 0.0f, 1.0f);
        if (d < 0.33f) {
            const f32 t = d / 0.33f;
            return {0.10f * (1.0f - t), 0.35f + 0.55f * t, 0.95f - 0.10f * t}; // deep blue -> cyan
        }
        if (d < 0.66f) {
            const f32 t = (d - 0.33f) / 0.33f;
            return {0.95f * t, 0.90f, 0.85f * (1.0f - t)}; // cyan -> yellow
        }
        const f32 t = (d - 0.66f) / 0.34f;
        return {0.95f + 0.05f * t, 0.90f * (1.0f - t) + 0.08f * t, 0.06f}; // yellow -> crimson red
    }

    void open_fracture_studio(bool dock_split = false) {
        win_fracture_studio_.open = true;
        win_fracture_studio_.minimized = false;
        win_fracture_studio_.z_order = ++floating_z_counter_;
        if (dock_split) {
            dock_window_as_tab(6, true);
        }
    }

    // Recolor every Mega-Batched Fracture Wall according to the active WP5 debug view mode.
    void apply_fracture_debug_colors(renderer::WorldRenderer& world) {
        for (auto& pw : fracture_placed_) {
            if (pw.mega_mesh.id == 0u || !pw.asset) continue;
            const usize n_pieces = pw.piece_vert_offset.size();
            const bool have_runtime = (pw.runtime_id != physics::kInvalidFractureInstance);

            // Precompute per-piece max incident bond damage when DamageHeatmap is active
            std::vector<f32> piece_dmg;
            if (fracture_debug_view_ == FractureDebugView::DamageHeatmap) {
                piece_dmg.assign(n_pieces, 0.0f);
                if (have_runtime) {
                    const auto& bonds = pw.asset->bonds;
                    for (usize bi = 0; bi < bonds.size(); ++bi) {
                        const f32 dmg = fracture_sys_.bond_intact(pw.runtime_id, static_cast<u32>(bi))
                                            ? fracture_sys_.bond_damage(pw.runtime_id, static_cast<u32>(bi))
                                            : 1.0f;
                        if (bonds[bi].a < n_pieces) piece_dmg[bonds[bi].a] = std::max(piece_dmg[bonds[bi].a], dmg);
                        if (bonds[bi].b < n_pieces) piece_dmg[bonds[bi].b] = std::max(piece_dmg[bonds[bi].b], dmg);
                    }
                }
            }

            for (usize pi = 0; pi < n_pieces; ++pi) {
                const u32 v0 = pw.piece_vert_offset[pi];
                const u32 vc = pw.piece_vert_count[pi];
                if (vc == 0u) continue;

                if (fracture_debug_view_ == FractureDebugView::None || fracture_debug_view_ == FractureDebugView::Bonds) {
                    for (u32 k = 0; k < vc; ++k) {
                        pw.world_verts[v0 + k].color = pw.base_verts[v0 + k].color;
                    }
                    continue;
                }

                Vec3 rgb{0.78f, 0.78f, 0.78f};
                if (fracture_debug_view_ == FractureDebugView::Cells) {
                    const f32 hue = std::fmod(static_cast<f32>(pi) * 0.61803399f, 1.0f);
                    rgb = fracture_hsv_rgb(hue, 0.74f, 0.88f);
                } else if (fracture_debug_view_ == FractureDebugView::DamageHeatmap) {
                    const f32 d = (pi < piece_dmg.size()) ? piece_dmg[pi] : 0.0f;
                    rgb = fracture_damage_heatmap(d);
                } else if (fracture_debug_view_ == FractureDebugView::Clusters) {
                    if (have_runtime) {
                        const auto cid = fracture_sys_.cluster_of_piece(pw.runtime_id, static_cast<u32>(pi));
                        const auto* cl = fracture_sys_.cluster(cid);
                        if (cl && cl->anchored) {
                            rgb = {0.26f, 0.44f, 0.64f}; // anchored static cluster
                        } else {
                            const f32 hue = std::fmod(static_cast<f32>(cid) * 0.38196601f, 1.0f);
                            rgb = fracture_hsv_rgb(hue, 0.85f, 0.94f);
                        }
                    }
                } else if (fracture_debug_view_ == FractureDebugView::Sleeping) {
                    if (have_runtime) {
                        const auto cid = fracture_sys_.cluster_of_piece(pw.runtime_id, static_cast<u32>(pi));
                        const auto* cl = fracture_sys_.cluster(cid);
                        if (!cl || cl->anchored) {
                            rgb = {0.42f, 0.44f, 0.48f}; // static anchored
                        } else {
                            bool awake = true;
                            if (fracture_bridge_ && fracture_backend_) {
                                const auto bh = fracture_bridge_->body_of(cid);
                                if (bh != physics::kInvalidFractureBody) {
                                    Vec3 lin{}, ang{};
                                    fracture_backend_->get_velocity(bh, lin, ang);
                                    awake = (math::length(lin) > 0.04f || math::length(ang) > 0.06f);
                                }
                            }
                            rgb = awake ? Vec3{0.18f, 0.92f, 0.42f} : Vec3{0.22f, 0.46f, 0.95f};
                        }
                    }
                }

                for (u32 k = 0; k < vc; ++k) {
                    const f32 mat_id_w = pw.base_verts[v0 + k].color.w;
                    pw.world_verts[v0 + k].color = {rgb.x, rgb.y, rgb.z, mat_id_w};
                }
            }
            world.update_vertices(pw.mega_mesh, pw.world_verts);
        }
    }

    // 3D Viewport overlay for WP5 Bonds / Debug Legend
    template <typename ProjFn>
    void draw_fracture_debug_overlay(renderer::UiOverlay& ui, const ProjFn& proj_pt, f32 m_x, f32 m_y, f32 sc) const {
        if (fracture_debug_view_ == FractureDebugView::None || fracture_placed_.empty()) return;

        if (fracture_debug_view_ == FractureDebugView::Bonds) {
            u32 lines_drawn = 0u;
            constexpr u32 kMaxBondLines = 1800u;
            for (const auto& pw : fracture_placed_) {
                if (!pw.asset) continue;
                const auto& bonds = pw.asset->bonds;
                const auto& pieces = pw.asset->pieces;
                const bool have_rt = (pw.runtime_id != physics::kInvalidFractureInstance);
                const usize stride = std::max<usize>(1u, bonds.size() / 600u);
                for (usize bi = 0; bi < bonds.size() && lines_drawn < kMaxBondLines; bi += stride) {
                    if (have_rt && !fracture_sys_.bond_intact(pw.runtime_id, static_cast<u32>(bi))) continue;
                    const auto& b = bonds[bi];
                    if (b.a >= pieces.size() || b.b >= pieces.size()) continue;

                    Vec3 pa = pw.position + pieces[b.a].mass.center_of_mass;
                    Vec3 pb = pw.position + pieces[b.b].mass.center_of_mass;
                    if (have_rt) {
                        const auto ca = fracture_sys_.cluster_of_piece(pw.runtime_id, b.a);
                        const auto cb = fracture_sys_.cluster_of_piece(pw.runtime_id, b.b);
                        if (const auto* cla = fracture_sys_.cluster(ca)) {
                            const auto Ra = physics::quat_to_mat3(math::normalize(cla->rotation));
                            const Vec3 c = pieces[b.a].mass.center_of_mass;
                            pa = cla->position + Vec3{
                                Ra.c[0].x * c.x + Ra.c[1].x * c.y + Ra.c[2].x * c.z,
                                Ra.c[0].y * c.x + Ra.c[1].y * c.y + Ra.c[2].y * c.z,
                                Ra.c[0].z * c.x + Ra.c[1].z * c.y + Ra.c[2].z * c.z,
                            };
                        }
                        if (const auto* clb = fracture_sys_.cluster(cb)) {
                            const auto Rb = physics::quat_to_mat3(math::normalize(clb->rotation));
                            const Vec3 c = pieces[b.b].mass.center_of_mass;
                            pb = clb->position + Vec3{
                                Rb.c[0].x * c.x + Rb.c[1].x * c.y + Rb.c[2].x * c.z,
                                Rb.c[0].y * c.x + Rb.c[1].y * c.y + Rb.c[2].y * c.z,
                                Rb.c[0].z * c.x + Rb.c[1].z * c.y + Rb.c[2].z * c.z,
                            };
                        }
                    }
                    Vec2 sa{}, sb{};
                    if (proj_pt(pa, sa) && proj_pt(pb, sb)) {
                        const f32 dmg = have_rt ? fracture_sys_.bond_damage(pw.runtime_id, static_cast<u32>(bi)) : 0.0f;
                        const Vec3 rgb = fracture_damage_heatmap(dmg);
                        ui.line(sa.x, sa.y, sb.x, sb.y, 1.35f * sc, {rgb.x, rgb.y, rgb.z, 0.85f});
                        ++lines_drawn;
                    }
                }
            }
        }

        // Compact legend badge in viewport corner
        static constexpr const char* kViewNames[6] = {
            "None", "WP5 Debug: Coloured Voronoi Cells", "WP5 Debug: Structural Bonds (Blue=Intact, Red=Critical)",
            "WP5 Debug: Damage Heat-Map (Blue=0% -> Red=100%)", "WP5 Debug: Connected Clusters (Blue=Anchored)",
            "WP5 Debug: Body State (Green=Awake, Blue=Sleeping, Grey=Static)"
        };
        const char* lbl = kViewNames[static_cast<u8>(fracture_debug_view_)];
        const f32 tw = ui.measure_text(lbl, 11.5f * sc) + 20.0f * sc;
        const f32 lx = m_x + 12.0f * sc;
        const f32 ly = m_y + 12.0f * sc;
        ui.rect_rounded(lx, ly, tw, 24.0f * sc, 6.0f * sc, {0.06f, 0.08f, 0.12f, 0.88f}, {0.96f, 0.62f, 0.16f, 0.85f}, 1.0f * sc);
        ui.text(lx + 10.0f * sc, ly + 5.0f * sc, lbl, 11.5f * sc, {0.98f, 0.88f, 0.62f, 1.0f});
    }

    // Bake current mesh / custom box with WP5 Fracture Studio settings, save .nfrac, and spawn in scene.
    bool bake_and_spawn_nfrac(renderer::WorldRenderer& world, bool save_disk, u32 override_cells = 0u) {
        Vec3 he = fracture_bake_half_ext_;
        Vec3 cam_fwd = last_cam_target_ - last_cam_pos_;
        cam_fwd = (math::length(cam_fwd) > 1e-4f) ? math::normalize(cam_fwd) : Vec3{0.0f, 0.0f, -1.0f};
        Vec3 pos = last_cam_pos_ + cam_fwd * 6.5f;
        pos.y = ground_height_at(pos.x, pos.z);
        std::string base_name = "fracture_asset";

        if (fracture_bake_from_selected_ && selected >= 0 && selected < static_cast<int>(entities.size())) {
            const auto& e = entities[static_cast<usize>(selected)];
            he = {
                std::max(0.15f, std::abs(e.half_extents.x * e.scale.x)),
                std::max(0.15f, std::abs(e.half_extents.y * e.scale.y)),
                std::max(0.08f, std::abs(e.half_extents.z * e.scale.z)),
            };
            pos = {e.position.x, e.position.y, e.position.z};
            base_name = e.name.empty() ? "selected_mesh" : e.name;
        }

        const u32 cells = (override_cells > 0u)
                              ? std::clamp(override_cells, 8u, 2048u)
                              : std::clamp(static_cast<u32>(fracture_ui_cells_), 8u, 2048u);
        const physics::ConvexMesh box = physics::make_box_mesh(he, {0.0f, he.y, 0.0f});
        physics::FractureParams fp{};
        fp.pattern = fracture_ui_pattern_;
        fp.cell_count = cells;
        fp.seed = 0x5EED5EEDull + static_cast<u64>(fracture_bake_seed_) * 131u;
        fp.impact_point = {0.0f, he.y, he.z};
        fp.impact_radius = std::max(0.45f, he.y * 0.45f);
        fp.radial_rings = 5u;
        fp.radial_spokes = 14u;
        fp.radial_normal = {0.0f, 0.0f, 1.0f};
        fp.brick_size = {0.40f, 0.18f, std::max(0.12f, he.z * 2.0f)};
        fp.grain_axis = {0.0f, 1.0f, 0.0f};
        fp.grain_stretch = 4.5f;

        const auto mat_spec = physics::fracture_material(fracture_ui_material_);
        auto asset = std::make_shared<physics::FractureAsset>();
        std::string err;
        const auto t0 = std::chrono::steady_clock::now();
        if (!physics::fracture({&box, 1}, fp, mat_spec, *asset, &err)) {
            toast("WP5 Fracture Bake failed: " + err);
            return false;
        }
        const f32 bake_ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();

        std::string saved_note;
        if (save_disk) {
            std::filesystem::path out_dir = std::filesystem::path("assets") / "fracture";
            std::error_code ec;
            std::filesystem::create_directories(out_dir, ec);
            for (char& ch : base_name) {
                if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-')) ch = '_';
            }
            const std::filesystem::path out_path = out_dir / (base_name + ".nfrac");
            if (physics::save_fracture_asset(*asset, out_path, &err)) {
                fracture_last_nfrac_path_ = out_path.string();
                saved_note = " -> saved " + out_path.string();
            } else {
                toast("Bake ok, but .nfrac save failed: " + err);
            }
        }

        const bool is_glass = (fracture_ui_material_ == physics::FractureMaterialPreset::Glass ||
                               fracture_ui_material_ == physics::FractureMaterialPreset::Ice);
        renderer::PbrMaterial pm{};
        if (is_glass) {
            pm.base_color_factor = {0.72f, 0.88f, 0.96f, 1.0f};
            pm.roughness = 0.08f; pm.transmission_factor = 0.85f; pm.ior = 1.52f; pm.alpha_blend = true;
        } else if (fracture_ui_material_ == physics::FractureMaterialPreset::Brick) {
            pm.base_color_factor = {0.68f, 0.30f, 0.22f, 1.0f}; pm.roughness = 0.86f;
        } else if (fracture_ui_material_ == physics::FractureMaterialPreset::Wood) {
            pm.base_color_factor = {0.64f, 0.46f, 0.28f, 1.0f}; pm.roughness = 0.78f;
        } else {
            pm.base_color_factor = {0.76f, 0.74f, 0.70f, 1.0f}; pm.roughness = 0.86f;
        }
        const renderer::MaterialId mat_id = world.add_material(pm);

        PlacedFractureWall pw{};
        pw.asset = asset;
        pw.position = pos;
        pw.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        pw.ground_y = pos.y;
        pw.half_extents = he;
        pw.anchor_to_ground = true;
        const f32 jagged = is_glass ? 0.0f : (cells > 400u ? 0.005f : 0.015f);
        build_mega_fracture_mesh(world, pw, mat_id, jagged, is_glass);
        fracture_placed_.push_back(std::move(pw));

        physics_world_dirty_ = true;
        rebuild_rigid_body_world();
        if (fracture_preview_cells_ && fracture_debug_view_ == FractureDebugView::None) {
            fracture_debug_view_ = FractureDebugView::Cells;
        }
        apply_fracture_debug_colors(world);
        scene_dirty = true;
        world.invalidate_shadows();
        toast(std::format("WP5 Baked {} pieces, {} bonds in {:.1f} ms{}",
                          asset->pieces.size(), asset->bonds.size(), bake_ms, saved_note));
        return true;
    }

    bool load_nfrac_into_scene(renderer::WorldRenderer& world, const std::string& path_str) {
        if (path_str.empty()) {
            toast("No .nfrac path set (bake an asset first!).");
            return false;
        }
        auto asset = std::make_shared<physics::FractureAsset>();
        std::string err;
        if (!physics::load_fracture_asset(*asset, std::filesystem::path(path_str), &err)) {
            toast("Load .nfrac failed: " + err);
            return false;
        }
        Vec3 cam_fwd = last_cam_target_ - last_cam_pos_;
        cam_fwd = (math::length(cam_fwd) > 1e-4f) ? math::normalize(cam_fwd) : Vec3{0.0f, 0.0f, -1.0f};
        Vec3 pos = last_cam_pos_ + cam_fwd * 6.5f;
        pos.y = ground_height_at(pos.x, pos.z);
        const Vec3 ext = asset->bounds_max - asset->bounds_min;
        renderer::PbrMaterial pm{};
        pm.base_color_factor = {0.75f, 0.73f, 0.69f, 1.0f};
        pm.roughness = 0.85f;
        const renderer::MaterialId mat_id = world.add_material(pm);

        PlacedFractureWall pw{};
        pw.asset = asset;
        pw.position = pos;
        pw.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        pw.ground_y = pos.y;
        pw.half_extents = {std::max(0.2f, ext.x * 0.5f), std::max(0.2f, ext.y * 0.5f), std::max(0.1f, ext.z * 0.5f)};
        pw.anchor_to_ground = true;
        build_mega_fracture_mesh(world, pw, mat_id, 0.012f, false);
        fracture_placed_.push_back(std::move(pw));
        physics_world_dirty_ = true;
        rebuild_rigid_body_world();
        apply_fracture_debug_colors(world);
        scene_dirty = true;
        world.invalidate_shadows();
        toast(std::format("Loaded .nfrac: {} pieces, {} bonds from {}", asset->pieces.size(), asset->bonds.size(), path_str));
        return true;
    }

    void draw_fracture_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui,
                                     renderer::WorldRenderer& world, const platform::Input&,
                                     f32 sc, bool focused, bool lmb_dbl) {
        const auto& theme = renderer::kNovaStudioTheme;
        const Vec4 col_card    = theme.card;
        const Vec4 col_border  = theme.border;
        const Vec4 col_text    = theme.text;
        const Vec4 col_muted   = theme.muted_text;
        const Vec4 col_accent  = theme.accent;
        const Vec4 col_green   = theme.positive;
        const Vec4 col_amber   = theme.warning;
        const Vec4 col_danger  = theme.danger;

        if (!uictx.begin_floating_window(win_fracture_studio_,
                                         "NOVA Fracture Studio (WP5)  -  .nfrac Baker & Structural Debug",
                                         renderer::UiIcon::Cube, col_amber,
                                         floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }
        const f32 x0 = uictx.x;
        const f32 w0 = uictx.w;
        const f32 pad = 6.0f * sc;
        const f32 row_h = 24.0f * sc;

        auto draw_slider = [&](u32 sid, const char* lbl, f32& val, f32 vmin, f32 vmax, Vec4 col, const char* fmt) {
            const f32 rh = 22.0f * sc;
            ui.text(x0, uictx.y + 4.0f * sc, lbl, 10.5f * sc, col_muted);
            char vbuf[32]{};
            std::snprintf(vbuf, sizeof(vbuf), fmt, val);
            const f32 vw = ui.measure_text(vbuf, 10.5f * sc);
            ui.text(x0 + w0 - vw, uictx.y + 4.0f * sc, vbuf, 10.5f * sc, col_text);
            const f32 bx = x0 + w0 * 0.38f;
            const f32 bw = std::max(40.0f * sc, w0 * 0.62f - vw - 8.0f * sc);
            const f32 by = uictx.y + rh * 0.5f - 3.0f * sc;
            ui.rect_rounded(bx, by, bw, 6.0f * sc, 3.0f * sc, theme.well, col_border, 1.0f * sc);
            const f32 frac = std::clamp((val - vmin) / std::max(vmax - vmin, 1e-5f), 0.0f, 1.0f);
            ui.rect_rounded(bx, by, std::max(4.0f * sc, bw * frac), 6.0f * sc, 3.0f * sc, col);
            const bool hov = !uictx.blocked && (uictx.mx >= bx && uictx.mx <= bx + bw &&
                                                uictx.my >= uictx.y && uictx.my <= uictx.y + rh);
            if (hov && uictx.lmb_press) active_slider_id_ = sid;
            if (!uictx.blocked && active_slider_id_ == sid && uictx.lmb_down) {
                const f32 nf = std::clamp((uictx.mx - bx) / std::max(bw, 1.0f), 0.0f, 1.0f);
                val = vmin + (vmax - vmin) * nf;
            }
            uictx.y += rh + 3.0f * sc;
        };

        // 1. Live Telemetry Card
        const auto fst = fracture_sys_.stats();
        ui.rect_rounded(x0, uictx.y, w0, 44.0f * sc, 6.0f * sc, col_card, col_border, 1.0f * sc);
        ui.text(x0 + 10.0f * sc, uictx.y + 5.0f * sc,
                std::format("Instances: {}  |  Clusters: {}  |  Intact Bonds: {}  |  Broken: {}",
                            fst.instances, fst.clusters, fst.intact_bonds, fst.broken_bonds),
                11.0f * sc, col_text);
        ui.text(x0 + 10.0f * sc, uictx.y + 23.0f * sc,
                std::format("Update: {:.2f} ms  |  Walls: {}  |  Whitewater Splash: {}",
                            fst.last_update_ms, fracture_placed_.size(), whitewater_sim_.stats().active_total),
                10.5f * sc, col_muted);
        uictx.y += 50.0f * sc;

        // 2. Source Mesh Selection
        ui.text(x0, uictx.y, "SOURCE GEOMETRY", 10.5f * sc, col_muted);
        uictx.y += 16.0f * sc;
        const f32 half_w = (w0 - pad) * 0.5f;
        if (uictx.button_at(x0, uictx.y, half_w, row_h, "Selected Entity Bounds",
                            fracture_bake_from_selected_, col_accent, 10.5f)) {
            fracture_bake_from_selected_ = true;
        }
        if (uictx.button_at(x0 + half_w + pad, uictx.y, half_w, row_h, "Custom Wall Box",
                            !fracture_bake_from_selected_, col_accent, 10.5f)) {
            fracture_bake_from_selected_ = false;
        }
        uictx.y += row_h + 6.0f * sc;

        if (!fracture_bake_from_selected_) {
            draw_slider(8501u, "Width (m)",  fracture_bake_half_ext_.x, 0.4f, 6.0f, col_accent, "%.2f");
            draw_slider(8502u, "Height (m)", fracture_bake_half_ext_.y, 0.4f, 5.0f, col_accent, "%.2f");
            draw_slider(8503u, "Depth (m)",  fracture_bake_half_ext_.z, 0.1f, 2.5f, col_accent, "%.2f");
        }

        // 3. Seed Pattern (5 modes)
        ui.text(x0, uictx.y, "VORONOI SEED PATTERN", 10.5f * sc, col_muted);
        uictx.y += 16.0f * sc;
        static constexpr const char* kPatNames[5] = {"Uniform", "Clustered", "Radial", "Brick", "Splinter"};
        const f32 pw5 = (w0 - pad * 4.0f) / 5.0f;
        for (int p = 0; p < 5; ++p) {
            const auto pat = static_cast<physics::FracturePattern>(p);
            if (uictx.button_at(x0 + static_cast<f32>(p) * (pw5 + pad), uictx.y, pw5, row_h,
                                kPatNames[p], fracture_ui_pattern_ == pat, col_amber, 10.0f)) {
                fracture_ui_pattern_ = pat;
            }
        }
        uictx.y += row_h + 6.0f * sc;

        // 4. Material Preset (7 engineering presets)
        ui.text(x0, uictx.y, "ENGINEERING MATERIAL PRESET", 10.5f * sc, col_muted);
        uictx.y += 16.0f * sc;
        static constexpr const char* kMatNames[7] = {"Concrete", "Brick", "Stone", "Wood", "Glass", "Ice", "Plaster"};
        const f32 mw4 = (w0 - pad * 3.0f) / 4.0f;
        for (int m = 0; m < 7; ++m) {
            const int row = m / 4;
            const int col = m % 4;
            const auto mp = static_cast<physics::FractureMaterialPreset>(m);
            if (uictx.button_at(x0 + static_cast<f32>(col) * (mw4 + pad),
                                uictx.y + static_cast<f32>(row) * (row_h + 4.0f * sc),
                                mw4, row_h, kMatNames[m], fracture_ui_material_ == mp, col_green, 10.0f)) {
                fracture_ui_material_ = mp;
            }
        }
        uictx.y += (row_h + 4.0f * sc) * 2.0f + 4.0f * sc;

        // 5. Parameters
        draw_slider(8504u, "Cell Count",       fracture_ui_cells_,     8.0f, 2048.0f, col_amber,  "%.0f");
        draw_slider(8505u, "Seed",             fracture_bake_seed_,    1.0f,  999.0f, col_muted,  "%.0f");
        draw_slider(8506u, "Blast Charge (TNT)", fracture_ui_tnt_kg_, 0.1f, 100.0f, col_danger, "%.1f kg");

        // 6. Preview / Bake / Load .nfrac actions
        if (uictx.button_at(x0, uictx.y, half_w, row_h,
                            fracture_preview_cells_ ? "Preview Coloured Cells: ON" : "Preview Coloured Cells: OFF",
                            fracture_preview_cells_, col_accent, 10.0f)) {
            fracture_preview_cells_ = !fracture_preview_cells_;
            fracture_debug_view_ = fracture_preview_cells_ ? FractureDebugView::Cells : FractureDebugView::None;
            apply_fracture_debug_colors(world);
        }
        if (uictx.button_at(x0 + half_w + pad, uictx.y, half_w, row_h, "SPAWN 2000-PIECE WALL",
                            false, col_danger, 10.0f)) {
            (void)bake_and_spawn_nfrac(world, false, 2000u);
        }
        uictx.y += row_h + 5.0f * sc;

        if (uictx.button_at(x0, uictx.y, half_w, 28.0f * sc, "BAKE & SAVE .nfrac", true, col_amber, 11.0f)) {
            (void)bake_and_spawn_nfrac(world, true, 0u);
        }
        if (uictx.button_at(x0 + half_w + pad, uictx.y, half_w, 28.0f * sc, "LOAD LAST .nfrac", false, col_green, 11.0f)) {
            (void)load_nfrac_into_scene(world, fracture_last_nfrac_path_);
        }
        uictx.y += 34.0f * sc;

        // 7. Debug Views (None / Cells / Bonds / Damage Heatmap / Clusters / Sleeping)
        ui.text(x0, uictx.y, "DEBUG VISUALIZATION MODES", 10.5f * sc, col_muted);
        uictx.y += 16.0f * sc;
        static constexpr const char* kDbgNames[6] = {"None", "Cells", "Bonds", "Damage Map", "Clusters", "Sleeping"};
        const f32 dw3 = (w0 - pad * 2.0f) / 3.0f;
        for (int d = 0; d < 6; ++d) {
            const int row = d / 3;
            const int col = d % 3;
            const auto dv = static_cast<FractureDebugView>(d);
            if (uictx.button_at(x0 + static_cast<f32>(col) * (dw3 + pad),
                                uictx.y + static_cast<f32>(row) * (row_h + 4.0f * sc),
                                dw3, row_h, kDbgNames[d], fracture_debug_view_ == dv, col_accent, 10.0f)) {
                fracture_debug_view_ = dv;
                fracture_preview_cells_ = (dv == FractureDebugView::Cells);
                apply_fracture_debug_colors(world);
            }
        }
        uictx.y += (row_h + 4.0f * sc) * 2.0f + 6.0f * sc;

        // 8. Instant Blast / Clear controls
        if (uictx.button_at(x0, uictx.y, half_w, 26.0f * sc, "DETONATE AT BASE", true, col_danger, 10.5f)) {
            if (!fracture_placed_.empty()) {
                const auto& pw = fracture_placed_.back();
                const Vec3 bp = pw.position + Vec3{0.0f, std::min(1.0f, pw.half_extents.y), pw.half_extents.z * 0.5f};
                if (!fracture_bridge_) rebuild_rigid_body_world();
                fracture_sys_.apply_explosion(bp, fracture_ui_tnt_kg_);
                if (fracture_bridge_) fracture_bridge_->update();
                apply_fracture_debug_colors(world);
                emit_houdini_crack_burst(bp, 0.35f, fracture_ui_tnt_kg_ * 8000.0f);
                play_spatial_ping(bp, 0.80f);
                toast(std::format("WP5 Blast ({:.1f} kg TNT) detonated!", fracture_ui_tnt_kg_));
            }
        }
        if (uictx.button_at(x0 + half_w + pad, uictx.y, half_w, 26.0f * sc, "CLEAR BAKED WALLS", false, col_muted, 10.5f)) {
            fracture_placed_.clear();
            rebuild_fracture_runtime();
            world.invalidate_shadows();
            toast("Cleared all baked fracture walls.");
        }
        uictx.y += 30.0f * sc;

        uictx.end_floating_window(win_fracture_studio_);
    }
