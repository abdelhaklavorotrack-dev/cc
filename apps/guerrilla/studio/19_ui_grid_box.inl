    // =========================================================================
    // NOVA STUDIO 1.0 — NATIVE GRID MATERIAL BOX STUDIO & PROCEDURAL PBR ASSET
    // Reusable modular 1x1x1 m (adjustable) material test object with:
    //   - Live Hardware GPU LookDev 3D Preview (slot 2) + Orbit / Zoom / Wireframe
    //   - Real-time Tileable PBR Map Generator (Albedo, Normal, Height, Roughness, AO, Metallic, Emissive)
    //   - 10 Material Variants (Clean, Worn, Cracked, Broken, Mossy, Paint, Rusty, Concrete, Metal, Sci-Fi)
    //   - Adjustable Dimensions (W/H/D), Bevel, Grid Density, UV Tiling, World-Lock, Material Slots (1/3/6)
    //   - Live 5-Tile Seamless Preview Strip + 1-Click 10-Variant Showcase Lineup + .GLB / PNG Export
    // =========================================================================

    void open_grid_box_studio(bool dock_split = false) {
        win_grid_box_studio_.open = true;
        win_grid_box_studio_.minimized = false;
        win_grid_box_studio_.z_order = ++floating_z_counter_;
        if (selected >= 0 && selected < static_cast<int>(entities.size()) &&
            entities[static_cast<usize>(selected)].kind == EntityKind::GridBox) {
            grid_box_studio_.cfg = entities[static_cast<usize>(selected)].grid_box_cfg.get();
            grid_box_studio_.dirty_mesh = true;
            grid_box_studio_.dirty_maps = true;
        }
        if (dock_split) {
            dock_window_as_tab(7, true);
        }
    }

    // Uploads a GridBoxPbrMaps bundle into a PbrMaterial (and returns the GPU handles for optional inspection).
    [[nodiscard]] renderer::MaterialId upload_grid_box_material(renderer::WorldRenderer& world,
                                                                const renderer::GridBoxConfig& cfg,
                                                                const renderer::GridBoxPbrMaps& maps,
                                                                rhi::TextureHandle* out_albedo = nullptr,
                                                                rhi::TextureHandle* out_normal = nullptr,
                                                                rhi::TextureHandle* out_orm = nullptr,
                                                                rhi::TextureHandle* out_ao = nullptr,
                                                                rhi::TextureHandle* out_emissive = nullptr) {
        const rhi::TextureHandle t_alb = world.upload_texture(maps.albedo, true, false);
        const rhi::TextureHandle t_nrm = world.upload_texture(maps.normal, false, true);
        const rhi::TextureHandle t_orm = world.upload_texture(maps.metallic_roughness, false, false);
        const rhi::TextureHandle t_ao  = world.upload_texture(maps.ao, false, false);
        const rhi::TextureHandle t_emi = maps.has_emissive ? world.upload_texture(maps.emissive, true, false)
                                                           : rhi::TextureHandle{};

        renderer::PbrMaterial pm{};
        pm.base_color = t_alb;
        pm.normal = t_nrm;
        pm.metallic_roughness = t_orm;
        pm.occlusion = t_ao;
        pm.emissive = t_emi;
        pm.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f};
        pm.metallic = 1.0f;
        pm.roughness = 1.0f;
        pm.normal_scale = std::clamp(cfg.normal_strength, 0.1f, 3.0f);
        pm.occlusion_strength = 0.85f;
        pm.emissive_factor = maps.has_emissive ? Vec3{2.4f, 2.6f, 3.0f} : Vec3{0.0f, 0.0f, 0.0f};
        if (cfg.variant == renderer::GridBoxVariant::Paint) {
            pm.clearcoat_factor = 0.25f;
            pm.clearcoat_roughness = 0.22f;
        } else if (cfg.variant == renderer::GridBoxVariant::Metal || cfg.variant == renderer::GridBoxVariant::SciFi) {
            pm.clearcoat_factor = 0.18f;
            pm.clearcoat_roughness = 0.18f;
        }

        if (out_albedo)   *out_albedo   = t_alb;
        if (out_normal)   *out_normal   = t_nrm;
        if (out_orm)      *out_orm      = t_orm;
        if (out_ao)       *out_ao       = t_ao;
        if (out_emissive) *out_emissive = t_emi;

        return world.add_material(pm);
    }

    // Rebuilds live preview textures & beveled mesh inside GridBoxStudioState (zero VRAM leaks via retire_texture).
    void refresh_grid_box_studio_gpu(renderer::WorldRenderer& world) {
        auto& g = grid_box_studio_;

        if (g.dirty_mesh || g.preview_mesh.id == 0u) {
            const renderer::MeshData md = renderer::make_grid_box_mesh(g.cfg, true);
            if (g.preview_mesh.id == 0u) {
                g.preview_mesh = world.upload_preview_static(md);
            } else {
                (void)world.replace_mesh(g.preview_mesh, md);
            }
            const auto slot_meshes = renderer::make_grid_box_slot_meshes(g.cfg, true);
            g.preview_slot_count = static_cast<u32>(std::min<usize>(slot_meshes.size(), 6u));
            for (u32 si = 0; si < g.preview_slot_count; ++si) {
                if (g.preview_slot_meshes[si].id == 0u) {
                    g.preview_slot_meshes[si] = world.upload_preview_static(slot_meshes[si]);
                } else {
                    (void)world.replace_mesh(g.preview_slot_meshes[si], slot_meshes[si]);
                }
            }
            g.dirty_mesh = false;
        }

        if (g.dirty_maps || !g.preview_mat.valid()) {
            const auto t0 = std::chrono::steady_clock::now();
            const renderer::GridBoxPbrMaps maps = renderer::make_grid_box_maps(g.cfg);
            const renderer::ImageData tile_strip = renderer::make_grid_box_tile_preview(g.cfg, 5u, 112u);
            const auto t1 = std::chrono::steady_clock::now();
            g.last_bake_ms = std::chrono::duration<f64, std::milli>(t1 - t0).count();

            // Safely retire previous preview GPU textures after 4 frames in flight
            world.retire_texture(g.tex_albedo);
            world.retire_texture(g.tex_normal);
            world.retire_texture(g.tex_height);
            world.retire_texture(g.tex_roughness);
            world.retire_texture(g.tex_ao);
            world.retire_texture(g.tex_metallic);
            world.retire_texture(g.tex_orm);
            world.retire_texture(g.tex_emissive);
            world.retire_texture(g.tex_tile_preview);

            world.begin_upload_batch();
            g.tex_albedo       = world.upload_texture(maps.albedo, true, false);
            g.tex_normal       = world.upload_texture(maps.normal, false, true);
            g.tex_height       = world.upload_texture(maps.height, false, false);
            g.tex_roughness    = world.upload_texture(maps.roughness, false, false);
            g.tex_ao           = world.upload_texture(maps.ao, false, false);
            g.tex_metallic     = world.upload_texture(maps.metallic, false, false);
            g.tex_orm          = world.upload_texture(maps.metallic_roughness, false, false);
            g.tex_emissive     = maps.has_emissive ? world.upload_texture(maps.emissive, true, false)
                                                   : rhi::TextureHandle{};
            g.tex_tile_preview = world.upload_texture(tile_strip, true, false);
            world.end_upload_batch();

            renderer::PbrMaterial pm{};
            pm.base_color = g.tex_albedo;
            pm.normal = g.tex_normal;
            pm.metallic_roughness = g.tex_orm;
            pm.occlusion = g.tex_ao;
            pm.emissive = g.tex_emissive;
            pm.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f};
            pm.metallic = 1.0f;
            pm.roughness = 1.0f;
            pm.normal_scale = std::clamp(g.cfg.normal_strength, 0.1f, 3.0f);
            pm.occlusion_strength = 0.85f;
            pm.emissive_factor = maps.has_emissive ? Vec3{2.4f, 2.6f, 3.0f} : Vec3{0.0f, 0.0f, 0.0f};
            if (g.cfg.variant == renderer::GridBoxVariant::Paint) {
                pm.clearcoat_factor = 0.25f;
                pm.clearcoat_roughness = 0.22f;
            } else if (g.cfg.variant == renderer::GridBoxVariant::Metal || g.cfg.variant == renderer::GridBoxVariant::SciFi) {
                pm.clearcoat_factor = 0.18f;
                pm.clearcoat_roughness = 0.18f;
            }

            if (!g.preview_mat.valid()) {
                g.preview_mat = world.add_material(pm);
            } else {
                world.update_material(g.preview_mat, pm);
            }
            g.dirty_maps = false;
        }
    }

    // Spawns a native NOVA Grid Material Box entity (1, 3, or 6 linked material-slot entities).
    int spawn_grid_box(renderer::WorldRenderer& world, Vec3 pos, const renderer::GridBoxConfig& cfg) {
        push_undo();
        const u32 n_slots = renderer::grid_box_slot_count(cfg.slot_mode);
        const auto slot_meshes = renderer::make_grid_box_slot_meshes(cfg, false);
        const u32 gid = (n_slots > 1u) ? next_group_id_++ : 0u;

        int first_idx = -1;
        world.begin_upload_batch();
        for (u32 si = 0; si < n_slots && si < slot_meshes.size(); ++si) {
            renderer::GridBoxConfig scfg = cfg;
            if (n_slots > 1u) {
                scfg.variant = cfg.slot_variants[si];
            }
            const renderer::GridBoxPbrMaps maps = renderer::make_grid_box_maps(scfg);
            const renderer::MaterialId mat_id = upload_grid_box_material(world, scfg, maps);

            CraftEntity e;
            const char* vname = renderer::grid_box_variant_name(scfg.variant);
            e.name = (n_slots == 1u)
                         ? std::format("GridBox_{}_{:02d}", vname, static_cast<int>(entities.size()) + 1)
                         : std::format("GridBox_{}_{}", renderer::grid_box_slot_name(cfg.slot_mode, si), vname);
            e.kind = EntityKind::GridBox;
            e.mesh = world.upload(slot_meshes[si]);
            e.material = mat_id;
            e.position = pos;
            e.scale = {1.0f, 1.0f, 1.0f};
            e.local_center = {0.0f, cfg.size.y * 0.5f, 0.0f};
            e.half_extents = {cfg.size.x * 0.5f, cfg.size.y * 0.5f, cfg.size.z * 0.5f};
            e.uv_tile = {1.0f, 1.0f}; // metric UVs are already baked into geometry according to world_lock_uv
            e.world_lock_uv = cfg.world_lock_uv;
            e.pom_depth = cfg.pom_depth;
            e.casts_shadow = true;
            e.has_collider = (si == 0u);
            e.phys.shape = physics::ShapeType::Box;
            e.phys.body_type = physics::BodyType::Static;
            e.phys.material = (scfg.variant == renderer::GridBoxVariant::Metal ||
                                  scfg.variant == renderer::GridBoxVariant::SciFi ||
                                  scfg.variant == renderer::GridBoxVariant::Rusty)
                                     ? physics::PhysicsMaterialPreset::Steel
                                     : physics::PhysicsMaterialPreset::Concrete;
            e.group_id = gid;
            e.grid_box_cfg = scfg;
            entities.push_back(std::move(e));
            if (first_idx < 0) first_idx = static_cast<int>(entities.size()) - 1;
        }
        world.end_upload_batch();

        if (first_idx >= 0) {
            selected = first_idx;
            inspect_sky = false;
            scene_dirty = true;
            world.invalidate_contact_ao();
            play_spatial_ping(pos, 0.65f);
            toast(std::format("Spawned NOVA Grid Material Box ({:.2f}x{:.2f}x{:.2f}m, {})",
                              cfg.size.x, cfg.size.y, cfg.size.z,
                              renderer::grid_box_variant_name(cfg.variant)));
        }
        return first_idx;
    }

    // Applies the current GridBoxConfig live onto the currently selected entity (in-place mesh + material update!).
    void apply_grid_box_to_selected(renderer::WorldRenderer& world, const renderer::GridBoxConfig& cfg) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) {
            toast("Select a Grid Material Box (or any mesh) first!");
            return;
        }
        auto& ent = entities[static_cast<usize>(selected)];
        world.begin_upload_batch();
        const renderer::GridBoxPbrMaps maps = renderer::make_grid_box_maps(cfg);
        const renderer::MaterialId new_mat = upload_grid_box_material(world, cfg, maps);
        world.end_upload_batch();

        if (ent.kind == EntityKind::GridBox && ent.mesh.id != 0u && ent.group_id == 0u) {
            const renderer::MeshData md = renderer::make_grid_box_mesh(cfg, false);
            (void)world.replace_mesh(ent.mesh, md);
            ent.local_center = {0.0f, cfg.size.y * 0.5f, 0.0f};
            ent.half_extents = {cfg.size.x * 0.5f, cfg.size.y * 0.5f, cfg.size.z * 0.5f};
        } else {
            // Floors, planes, walls & arbitrary meshes: apply metric 1m tiling (when world-locked) or direct uv_tile!
            if (cfg.world_lock_uv) {
                const f32 sx = std::max(0.5f, ent.half_extents.x * 2.0f * std::abs(ent.scale.x));
                const f32 sz = std::max(0.5f, ent.half_extents.z * 2.0f * std::abs(ent.scale.z));
                ent.uv_tile = {sx * cfg.uv_tile.x, sz * cfg.uv_tile.y};
            } else {
                ent.uv_tile = cfg.uv_tile;
            }
        }
        ent.material = new_mat;
        ent.pom_depth = cfg.pom_depth;
        ent.world_lock_uv = cfg.world_lock_uv;
        ent.grid_box_cfg = cfg;
        scene_dirty = true;
        world.invalidate_contact_ao();
        toast(std::format("Applied {}px Grid PBR '{}' to {}",
                          cfg.resolution, renderer::grid_box_variant_name(cfg.variant), ent.name));
    }

    // Spawns a 16x16m modular 4K PBR Grid Floor plane using the current GridBoxConfig!
    int spawn_grid_floor(renderer::WorldRenderer& world, Vec3 pos, const renderer::GridBoxConfig& cfg) {
        push_undo();
        world.begin_upload_batch();
        const renderer::GridBoxPbrMaps maps = renderer::make_grid_box_maps(cfg);
        const renderer::MaterialId new_mat = upload_grid_box_material(world, cfg, maps);
        world.end_upload_batch();

        constexpr f32 kFloorSize = 16.0f;
        CraftEntity e;
        e.name = std::format("GridFloor_{}_{:02d}", renderer::grid_box_variant_name(cfg.variant),
                             static_cast<int>(entities.size()) + 1);
        e.kind = EntityKind::Plane;
        e.mesh = m_plane_;
        e.material = new_mat;
        e.position = pos;
        e.scale = {kFloorSize / 8.0f, 1.0f, kFloorSize / 8.0f};
        e.local_center = {0.0f, 0.0f, 0.0f};
        e.half_extents = {4.0f, 0.05f, 4.0f};
        e.uv_tile = {kFloorSize * cfg.uv_tile.x, kFloorSize * cfg.uv_tile.y};
        e.world_lock_uv = cfg.world_lock_uv;
        e.pom_depth = cfg.pom_depth;
        e.casts_shadow = false;
        e.has_collider = true;
        e.phys.shape = physics::ShapeType::Box;
        e.phys.body_type = physics::BodyType::Static;
        e.grid_box_cfg = cfg;
        entities.push_back(std::move(e));
        selected = static_cast<int>(entities.size()) - 1;
        inspect_sky = false;
        scene_dirty = true;
        world.invalidate_contact_ao();
        toast(std::format("Spawned 16x16m Grid Floor ({}px, {})",
                          cfg.resolution, renderer::grid_box_variant_name(cfg.variant)));
        return selected;
    }

    // Spawns all 10 NOVA Grid Material Box variants in a neat 2x5 showcase grid right in front of the camera!
    void spawn_grid_box_variant_lineup(renderer::WorldRenderer& world, Vec3 origin, Vec3 right_dir, Vec3 fwd_dir) {
        push_undo();
        const Vec3 rx = math::normalize(Vec3{right_dir.x, 0.0f, right_dir.z});
        const Vec3 fz = math::normalize(Vec3{fwd_dir.x, 0.0f, fwd_dir.z});
        const f32 spacing_x = std::max(grid_box_studio_.cfg.size.x, 1.0f) + 0.35f;
        const f32 spacing_z = std::max(grid_box_studio_.cfg.size.z, 1.0f) + 0.45f;

        renderer::GridBoxConfig base = grid_box_studio_.cfg;
        base.slot_mode = renderer::GridBoxSlotMode::Unified;
        const renderer::MeshData shared_md = renderer::make_grid_box_mesh(base, false);
        const renderer::MeshId shared_mesh = world.upload(shared_md);

        world.begin_upload_batch();
        int last_idx = -1;
        for (u32 vi = 0; vi < static_cast<u32>(renderer::GridBoxVariant::Count); ++vi) {
            renderer::GridBoxConfig vc = base;
            vc.variant = static_cast<renderer::GridBoxVariant>(vi);
            vc.seed = base.seed + vi * 3u;
            const renderer::GridBoxPbrMaps maps = renderer::make_grid_box_maps(vc);
            const renderer::MaterialId mat_id = upload_grid_box_material(world, vc, maps);

            const int col = static_cast<int>(vi % 5u) - 2;
            const int row = static_cast<int>(vi / 5u);
            Vec3 p = origin + rx * (static_cast<f32>(col) * spacing_x) + fz * (static_cast<f32>(row) * spacing_z);
            p.y = ground_height_at(p.x, p.z);

            CraftEntity e;
            e.name = std::format("GridBox_{:02d}_{}", vi + 1u, renderer::grid_box_variant_name(vc.variant));
            e.kind = EntityKind::GridBox;
            e.mesh = shared_mesh;
            e.material = mat_id;
            e.position = p;
            e.scale = {1.0f, 1.0f, 1.0f};
            e.local_center = {0.0f, vc.size.y * 0.5f, 0.0f};
            e.half_extents = {vc.size.x * 0.5f, vc.size.y * 0.5f, vc.size.z * 0.5f};
            e.uv_tile = {1.0f, 1.0f};
            e.world_lock_uv = vc.world_lock_uv;
            e.pom_depth = vc.pom_depth;
            e.casts_shadow = true;
            e.has_collider = true;
            e.phys.shape = physics::ShapeType::Box;
            e.grid_box_cfg = vc;
            entities.push_back(std::move(e));
            last_idx = static_cast<int>(entities.size()) - 1;
        }
        world.end_upload_batch();

        if (last_idx >= 0) {
            selected = last_idx;
            inspect_sky = false;
            scene_dirty = true;
            world.invalidate_contact_ao();
            toast("Spawned all 10 NOVA Grid Material Box variants (Clean -> Sci-Fi)!");
        }
    }

    // Exports the Grid Material Box mesh (.glb) + all 7 lossless PBR maps (.png) into Assets/.
    void export_grid_box_assets() {
        const auto& cfg = grid_box_studio_.cfg;
        const std::string vname = renderer::grid_box_variant_name(cfg.variant);
        const std::filesystem::path root = (project_active && !current_project_root.empty())
                                               ? current_project_root
                                               : std::filesystem::current_path();
        const std::filesystem::path mdl_dir = root / "Assets" / "Models";
        const std::filesystem::path tex_dir = root / "Assets" / "Textures" / ("GridBox_" + vname);
        std::error_code ec;
        std::filesystem::create_directories(mdl_dir, ec);
        std::filesystem::create_directories(tex_dir, ec);

        const renderer::MeshData md = renderer::make_grid_box_mesh(cfg, false);
        renderer::GlbExportMaterial gm{};
        gm.name = "NOVA_GridBox_" + vname;
        gm.metallic = (cfg.variant == renderer::GridBoxVariant::Metal) ? 0.90f
                    : (cfg.variant == renderer::GridBoxVariant::SciFi) ? 0.68f : 0.08f;
        gm.roughness = (cfg.variant == renderer::GridBoxVariant::Concrete) ? 0.84f : 0.50f;
        const std::filesystem::path glb_path = mdl_dir / std::format("NOVA_GridBox_{}.glb", vname);
        const bool ok_glb = renderer::save_mesh_glb(glb_path, md, gm, "NOVA_GridMaterialBox");

        const renderer::GridBoxPbrMaps maps = renderer::make_grid_box_maps(cfg);
        bool ok_png = true;
        ok_png &= renderer::save_image_png(tex_dir / "albedo.png", maps.albedo);
        ok_png &= renderer::save_image_png(tex_dir / "normal.png", maps.normal);
        ok_png &= renderer::save_image_png(tex_dir / "height.png", maps.height);
        ok_png &= renderer::save_image_png(tex_dir / "roughness.png", maps.roughness);
        ok_png &= renderer::save_image_png(tex_dir / "ao.png", maps.ao);
        ok_png &= renderer::save_image_png(tex_dir / "metallic.png", maps.metallic);
        ok_png &= renderer::save_image_png(tex_dir / "orm_gltf.png", maps.metallic_roughness);
        if (maps.has_emissive) {
            ok_png &= renderer::save_image_png(tex_dir / "emissive.png", maps.emissive);
        }

        if (ok_glb && ok_png) {
            toast(std::format("Exported NOVA_GridBox_{}.glb + 7 PBR PNG maps to Assets/", vname));
        } else {
            toast("Grid Box export partially failed (check Assets/ write permissions)");
        }
    }

    // Draws the NOVA Grid Material Box Studio floating/dockable window (wid == 7).
    void draw_grid_box_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui,
                                     renderer::WorldRenderer& world, const platform::Input& input,
                                     const renderer::Camera& cam, f32 sc, bool focused, bool lmb_dbl) {
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 nova_orange{0.96f, 0.46f, 0.10f, 1.0f};

        if (!uictx.begin_floating_window(win_grid_box_studio_,
                                         "NOVA Engine  —  Grid Material Box Studio (PBR · Tileable · Modular)",
                                         renderer::UiIcon::Cube, nova_orange, floating_z_counter_,
                                         focused, lmb_dbl, 0.0f)) {
            return;
        }

        auto& g = grid_box_studio_;
        auto& cfg = g.cfg;
        refresh_grid_box_studio_gpu(world);

        const f32 x0 = uictx.x;
        const f32 y0 = uictx.y;
        const f32 total_w = uictx.w;
        const f32 body_h = std::max(320.0f * sc, win_grid_box_studio_.h - 46.0f * sc);

        // Two-column layout inspired by the NOVA Engine Grid Material Box sheet:
        // Left (~37%): Interactive 3D Hardware GPU LookDev Stage + Spawn/Export CTAs
        // Right (~63%): 6 PBR Maps Strip + 10 Variants Grid + Controls + 5-Tile Seamless Preview
        const f32 gap = 10.0f * sc;
        const f32 left_w  = std::clamp(total_w * 0.37f, 250.0f * sc, 410.0f * sc);
        const f32 right_x = x0 + left_w + gap;
        const f32 right_w = std::max(260.0f * sc, total_w - left_w - gap);

        // ============================================================
        // LEFT COLUMN: LIVE 3D HARDWARE LOOKDEV STAGE (OR INSPECTED MAP)
        // ============================================================
        const f32 stage_h = std::clamp(body_h * 0.58f, 200.0f * sc, 360.0f * sc);
        ui.rect_rounded(x0, y0, left_w, stage_h, 7.0f * sc, Vec4{0.055f, 0.062f, 0.078f, 1.0f}, theme.border_strong, 1.0f * sc);

        const bool hov_stage = !uictx.blocked &&
                               (uictx.mx >= x0 && uictx.mx <= x0 + left_w &&
                                uictx.my >= y0 && uictx.my <= y0 + stage_h);

        if (g.inspected_map < 0) {
            // Orbit + Zoom interaction inside 3D LookDev Stage
            if (hov_stage && uictx.lmb_press) {
                g.orbit_dragging = true;
                g.orbit_last_mouse = {uictx.mx, uictx.my};
            }
            if (!uictx.lmb_down) g.orbit_dragging = false;
            if (g.orbit_dragging && !uictx.blocked) {
                const f32 dx = uictx.mx - g.orbit_last_mouse.x;
                const f32 dy = uictx.my - g.orbit_last_mouse.y;
                g.orbit_last_mouse = {uictx.mx, uictx.my};
                g.yaw   -= dx * 0.011f;
                g.pitch  = std::clamp(g.pitch + dy * 0.009f, -1.25f, 1.25f);
            } else if (g.auto_spin) {
                g.yaw += 0.012f;
            }
            if (hov_stage && std::abs(input.wheel_delta()) > 0.01f) {
                g.zoom = std::clamp(g.zoom * (1.0f + input.wheel_delta() * 0.10f), 0.55f, 2.4f);
            }

            // Queue Hardware GPU LookDev Preview on dedicated Slot 2!
            renderer::WorldRenderer::StudioPreviewDesc desc{};
            desc.slot = 2u;
            desc.width  = std::clamp(static_cast<u32>(std::round(left_w * 1.25f)), 256u, 768u);
            desc.height = std::clamp(static_cast<u32>(std::round(stage_h * 1.25f)), 256u, 768u);
            desc.fov_y = 0.62f;
            desc.wireframe = g.wireframe;
            desc.transparent_bg = false;
            const f32 max_dim = std::max({cfg.size.x, cfg.size.y, cfg.size.z, 0.25f});
            const f32 cam_d = (2.15f * max_dim) / std::clamp(g.zoom, 0.55f, 2.4f);
            const f32 cy_a = std::cos(g.yaw), sy_a = std::sin(g.yaw);
            const f32 cp_a = std::cos(g.pitch), sp_a = std::sin(g.pitch);
            desc.camera_pos = {cam_d * cp_a * sy_a, cam_d * sp_a, cam_d * cp_a * cy_a};
            desc.camera_target = {0.0f, 0.0f, 0.0f};
            if (g.preview_mesh.id != 0u && g.preview_mat.valid()) {
                renderer::WorldRenderer::StudioPreviewItem it{};
                it.mesh = g.preview_mesh;
                it.material = g.preview_mat;
                it.transform = math::Mat4::identity();
                it.uv_tile = 1.0f;
                desc.items.push_back(it);
            }
            const rhi::TextureHandle stage_tex = world.queue_studio_preview(std::move(desc));
            if (stage_tex.valid()) {
                ui.textured_rect(x0 + 1.5f * sc, y0 + 1.5f * sc, left_w - 3.0f * sc, stage_h - 3.0f * sc, stage_tex);
            }

            // Top-left HUD pill: Dimensions & Grid Density
            const std::string hud_s = std::format("{:.2f} x {:.2f} x {:.2f} m  |  {}x{}  |  {}",
                                                  cfg.size.x, cfg.size.y, cfg.size.z,
                                                  cfg.grid_density, cfg.grid_density,
                                                  renderer::grid_box_variant_name(cfg.variant));
            const f32 hw = ui.measure_text(hud_s, 10.0f * sc) + 14.0f * sc;
            ui.rect_rounded(x0 + 8.0f * sc, y0 + 8.0f * sc, std::min(hw, left_w - 16.0f * sc), 20.0f * sc,
                            4.0f * sc, renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.82f), nova_orange, 1.0f * sc);
            ui.text(x0 + 14.0f * sc, y0 + 12.5f * sc, hud_s, 10.0f * sc, theme.text);

            // Bottom stage mini toolbar: SPIN | WIRE | RESET | Bake telemetry
            const f32 tby = y0 + stage_h - 26.0f * sc;
            if (uictx.button_at(x0 + 8.0f * sc, tby, 46.0f * sc, 20.0f * sc, "SPIN", g.auto_spin, nova_orange, 9.5f)) {
                g.auto_spin = !g.auto_spin;
            }
            if (uictx.button_at(x0 + 58.0f * sc, tby, 46.0f * sc, 20.0f * sc, "WIRE", g.wireframe, theme.accent, 9.5f)) {
                g.wireframe = !g.wireframe;
            }
            if (uictx.button_at(x0 + 108.0f * sc, tby, 50.0f * sc, 20.0f * sc, "RESET", false, theme.muted_text, 9.5f)) {
                g.yaw = 0.68f; g.pitch = 0.42f; g.zoom = 1.05f;
            }
            const std::string bake_s = std::format("{}px  {:.0f}ms", cfg.resolution, g.last_bake_ms);
            const f32 bsw = ui.measure_text(bake_s, 9.5f * sc);
            ui.text(x0 + left_w - bsw - 8.0f * sc, tby + 4.5f * sc, bake_s, 9.5f * sc, theme.muted_text);
        } else {
            // Enlarged 2D PBR Map Inspector mode
            const char* map_names[6] = {"Albedo (sRGB)", "Normal (Tangent)", "Height", "Roughness", "AO / POM Cavity", "Metallic"};
            const rhi::TextureHandle map_tex[6] = {g.tex_albedo, g.tex_normal, g.tex_height, g.tex_roughness, g.tex_ao, g.tex_metallic};
            const int mi = std::clamp(g.inspected_map, 0, 5);
            const f32 pad = 10.0f * sc;
            const f32 sq = std::min(left_w - pad * 2.0f, stage_h - 38.0f * sc);
            const f32 mx_img = x0 + (left_w - sq) * 0.5f;
            const f32 my_img = y0 + 28.0f * sc;
            if (map_tex[mi].valid()) {
                ui.textured_rect(mx_img, my_img, sq, sq, map_tex[mi]);
                ui.rect_outline(mx_img, my_img, sq, sq, 1.0f * sc, nova_orange);
            }
            ui.text(x0 + 10.0f * sc, y0 + 8.0f * sc, std::format("MAP INSPECT: {}", map_names[mi]), 10.5f * sc, nova_orange);
            if (uictx.button_at(x0 + left_w - 92.0f * sc, y0 + 5.0f * sc, 84.0f * sc, 20.0f * sc,
                                "BACK TO 3D", false, nova_orange, 9.5f)) {
                g.inspected_map = -1;
            }
        }

        // Left-column Action Buttons below 3D Stage
        f32 ly = y0 + stage_h + 8.0f * sc;
        const Vec3 fwd_c = math::normalize(cam.target - cam.position);
        const Vec3 right_c = math::normalize(math::cross(fwd_c, {0.0f, 1.0f, 0.0f}));
        auto spawn_pos = [&]() -> Vec3 {
            Vec3 p = cam.position + Vec3{fwd_c.x, 0.0f, fwd_c.z} * 3.8f;
            p.y = ground_height_at(p.x, p.z);
            return p;
        };

        const f32 sp_w = (left_w - 6.0f * sc) * 0.5f;
        if (uictx.button_at(x0, ly, sp_w, 30.0f * sc, "+ SPAWN BOX", true, nova_orange, 11.0f)) {
            spawn_grid_box(world, spawn_pos(), cfg);
        }
        if (uictx.button_at(x0 + sp_w + 6.0f * sc, ly, sp_w, 30.0f * sc, "+ GRID FLOOR", true, theme.accent, 11.0f)) {
            spawn_grid_floor(world, spawn_pos(), cfg);
        }
        ly += 35.0f * sc;

        const f32 bw2 = (left_w - 6.0f * sc) * 0.5f;
        const bool has_sel = (selected >= 0 && selected < static_cast<int>(entities.size()));
        if (uictx.button_at(x0, ly, bw2, 26.0f * sc, "APPLY TO FLOOR / SEL", false,
                            has_sel ? theme.positive : theme.muted_text, 10.0f)) {
            apply_grid_box_to_selected(world, cfg);
        }
        if (uictx.button_at(x0 + bw2 + 6.0f * sc, ly, bw2, 26.0f * sc, "+ ALL 10 VARIANTS", false, theme.accent, 10.5f)) {
            Vec3 p = cam.position + Vec3{fwd_c.x, 0.0f, fwd_c.z} * 5.2f;
            p.y = ground_height_at(p.x, p.z);
            spawn_grid_box_variant_lineup(world, p, right_c, fwd_c);
        }
        ly += 31.0f * sc;

        if (uictx.button_at(x0, ly, left_w, 24.0f * sc, "EXPORT .GLB + 7 PBR PNG MAPS", false, theme.warning, 10.5f)) {
            export_grid_box_assets();
        }
        ly += 30.0f * sc;

        // Compact Material Slots selector under buttons on left column
        ui.rect_rounded(x0, ly, left_w, 72.0f * sc, 6.0f * sc, theme.card, theme.border, 1.0f * sc);
        ui.text(x0 + 8.0f * sc, ly + 6.0f * sc, "MATERIAL SLOTS", 10.0f * sc, nova_orange);
        const f32 sm_y = ly + 22.0f * sc;
        const f32 sm_w = (left_w - 24.0f * sc) / 3.0f;
        const char* sm_lbls[3] = {"Unified (1)", "Top/Side/Bot", "Per-Face (6)"};
        for (int mi = 0; mi < 3; ++mi) {
            const auto mode = static_cast<renderer::GridBoxSlotMode>(mi);
            if (uictx.button_at(x0 + 8.0f * sc + static_cast<f32>(mi) * (sm_w + 4.0f * sc), sm_y,
                                sm_w, 20.0f * sc, sm_lbls[mi], cfg.slot_mode == mode, nova_orange, 9.5f)) {
                cfg.slot_mode = mode;
                g.active_slot = 0;
                g.dirty_mesh = true;
            }
        }
        const u32 scnt = renderer::grid_box_slot_count(cfg.slot_mode);
        g.active_slot = std::clamp(g.active_slot, 0, static_cast<int>(scnt) - 1);
        const f32 sl_y = ly + 46.0f * sc;
        const f32 sl_w = (left_w - 16.0f * sc - static_cast<f32>(scnt - 1u) * 3.0f * sc) / static_cast<f32>(scnt);
        for (u32 si = 0; si < scnt; ++si) {
            const bool act = (g.active_slot == static_cast<int>(si));
            const Vec3 sw = renderer::grid_box_variant_swatch(scnt == 1u ? cfg.variant : cfg.slot_variants[si]);
            if (uictx.button_at(x0 + 8.0f * sc + static_cast<f32>(si) * (sl_w + 3.0f * sc), sl_y,
                                sl_w, 20.0f * sc, renderer::grid_box_slot_name(cfg.slot_mode, si),
                                act, Vec4{sw.x, sw.y, sw.z, 1.0f}, 9.0f)) {
                g.active_slot = static_cast<int>(si);
                if (scnt > 1u) {
                    cfg.variant = cfg.slot_variants[si];
                    g.dirty_maps = true;
                }
            }
        }

        // ============================================================
        // RIGHT COLUMN: PBR MAPS + 10 VARIANTS + CONTROLS + TILE PREVIEW
        // ============================================================
        f32 ry = y0;

        // 1. MATERIAL MAPS (PBR) — 6 Live Texture Thumbnails
        const f32 map_pad = 6.0f * sc;
        const f32 map_sz  = std::clamp((right_w - map_pad * 5.0f - 16.0f * sc) / 6.0f, 44.0f * sc, 78.0f * sc);
        const f32 maps_card_h = map_sz + 40.0f * sc;
        ui.rect_rounded(right_x, ry, right_w, maps_card_h, 6.0f * sc, theme.card, theme.border, 1.0f * sc);
        ui.rect(right_x + 8.0f * sc, ry + 7.0f * sc, 2.5f * sc, 12.0f * sc, nova_orange);
        ui.text(right_x + 15.0f * sc, ry + 6.0f * sc, "Material Maps (4K PBR)", 10.5f * sc, theme.text);

        // Quality selector pills (Fast / High / Ultra) + Resolution pills (512 / 1K / 2K / 4K) on right of header
        const u32 res_opts[4] = {512u, 1024u, 2048u, 4096u};
        const char* res_lbls[4] = {"512", "1K", "2K", "4K"};
        for (int ri = 0; ri < 4; ++ri) {
            const f32 rx_btn = right_x + right_w - static_cast<f32>(4 - ri) * 32.0f * sc - 4.0f * sc;
            if (uictx.button_at(rx_btn, ry + 4.0f * sc, 29.0f * sc, 17.0f * sc, res_lbls[ri],
                                cfg.resolution == res_opts[ri], nova_orange, 8.8f)) {
                cfg.resolution = res_opts[ri];
                g.dirty_maps = true;
            }
        }
        const char* qual_lbls[3] = {"Fast", "High", "Ultra"};
        const f32 q_base_x = right_x + right_w - 4.0f * 32.0f * sc - 12.0f * sc;
        for (int qi = 0; qi < 3; ++qi) {
            const f32 qx_btn = q_base_x - static_cast<f32>(3 - qi) * 36.0f * sc;
            if (uictx.button_at(qx_btn, ry + 4.0f * sc, 33.0f * sc, 17.0f * sc, qual_lbls[qi],
                                cfg.quality == static_cast<u32>(qi), theme.accent, 8.8f)) {
                cfg.quality = static_cast<u32>(qi);
                g.dirty_maps = true;
            }
        }

        const char* map_lbl[6] = {"Albedo", "Normal", "Height", "Roughness", "AO", "Metallic"};
        const rhi::TextureHandle map_h[6] = {g.tex_albedo, g.tex_normal, g.tex_height, g.tex_roughness, g.tex_ao, g.tex_metallic};
        const f32 row_w = map_sz * 6.0f + map_pad * 5.0f;
        const f32 mx0 = right_x + (right_w - row_w) * 0.5f;
        const f32 my0 = ry + 24.0f * sc;
        for (int i = 0; i < 6; ++i) {
            const f32 tx = mx0 + static_cast<f32>(i) * (map_sz + map_pad);
            const bool sel_m = (g.inspected_map == i);
            const bool hov_m = !uictx.blocked && (uictx.mx >= tx && uictx.mx <= tx + map_sz &&
                                                  uictx.my >= my0 && uictx.my <= my0 + map_sz);
            if (map_h[i].valid()) {
                ui.textured_rect(tx, my0, map_sz, map_sz, map_h[i]);
            } else {
                ui.rect_rounded(tx, my0, map_sz, map_sz, 4.0f * sc, theme.well);
            }
            ui.rect_outline(tx, my0, map_sz, map_sz, sel_m ? 1.8f * sc : 1.0f * sc,
                            sel_m ? nova_orange : (hov_m ? theme.text : theme.border_strong));
            if (hov_m && uictx.lmb_press) {
                g.inspected_map = (g.inspected_map == i) ? -1 : i;
            }
            const f32 lw = ui.measure_text(map_lbl[i], 9.2f * sc);
            ui.text(tx + (map_sz - lw) * 0.5f, my0 + map_sz + 3.0f * sc, map_lbl[i], 9.2f * sc,
                    sel_m ? nova_orange : theme.muted_text);
        }
        ry += maps_card_h + 7.0f * sc;

        // 2. VARIANTS (10) — 5x2 Grid
        const f32 var_card_h = 84.0f * sc;
        ui.rect_rounded(right_x, ry, right_w, var_card_h, 6.0f * sc, theme.card, theme.border, 1.0f * sc);
        ui.rect(right_x + 8.0f * sc, ry + 7.0f * sc, 2.5f * sc, 12.0f * sc, nova_orange);
        ui.text(right_x + 15.0f * sc, ry + 6.0f * sc,
                scnt > 1u ? std::format("Variants (assigning slot: {})", renderer::grid_box_slot_name(cfg.slot_mode, static_cast<u32>(g.active_slot)))
                          : "Variants (10 PBR Presets)",
                10.5f * sc, theme.text);

        const f32 vw = (right_w - 16.0f * sc - 4.0f * 5.0f * sc) / 5.0f;
        const f32 vh = 24.0f * sc;
        for (int vi = 0; vi < 10; ++vi) {
            const int col = vi % 5;
            const int row = vi / 5;
            const f32 vx = right_x + 8.0f * sc + static_cast<f32>(col) * (vw + 5.0f * sc);
            const f32 vy = ry + 24.0f * sc + static_cast<f32>(row) * (vh + 5.0f * sc);
            const auto vv = static_cast<renderer::GridBoxVariant>(vi);
            const bool active_v = (cfg.variant == vv);
            const Vec3 sw = renderer::grid_box_variant_swatch(vv);
            const Vec4 sw4{sw.x, sw.y, sw.z, 1.0f};
            const bool hov_v = !uictx.blocked && (uictx.mx >= vx && uictx.mx <= vx + vw &&
                                                  uictx.my >= vy && uictx.my <= vy + vh);
            ui.rect_rounded(vx, vy, vw, vh, 4.0f * sc,
                            active_v ? renderer::ui_tint(theme.well, nova_orange, 0.30f)
                                     : (hov_v ? renderer::ui_tint(theme.well, sw4, 0.22f) : theme.well),
                            active_v ? nova_orange : theme.border_strong, active_v ? 1.4f * sc : 1.0f * sc);
            ui.rect_rounded(vx + 5.0f * sc, vy + 5.0f * sc, 11.0f * sc, vh - 10.0f * sc, 2.5f * sc, sw4);
            ui.text(vx + 20.0f * sc, uictx.text_y(vy, vh, 10.0f * sc),
                    renderer::grid_box_variant_name(vv), 10.0f * sc, active_v ? theme.text : theme.muted_text);
            if (hov_v && uictx.lmb_press) {
                cfg.variant = vv;
                if (scnt > 1u) {
                    cfg.slot_variants[static_cast<usize>(g.active_slot)] = vv;
                } else {
                    for (auto& sv : cfg.slot_variants) sv = vv;
                }
                g.dirty_maps = true;
            }
        }
        ry += var_card_h + 7.0f * sc;

        // 3. GEOMETRY, GRID DENSITY, TILING & DAMAGE CONTROLS
        const f32 ctrl_h = 166.0f * sc;
        ui.rect_rounded(right_x, ry, right_w, ctrl_h, 6.0f * sc, theme.card, theme.border, 1.0f * sc);
        ui.rect(right_x + 8.0f * sc, ry + 7.0f * sc, 2.5f * sc, 12.0f * sc, nova_orange);
        ui.text(right_x + 15.0f * sc, ry + 6.0f * sc, "Dimensions, Grid Density, Tiling & Damage", 10.5f * sc, theme.text);

        // Quick 1x1x1m reset button
        if (uictx.button_at(right_x + right_w - 74.0f * sc, ry + 4.0f * sc, 66.0f * sc, 17.0f * sc,
                            "1x1x1 m", false, nova_orange, 9.0f)) {
            cfg.size = {1.0f, 1.0f, 1.0f};
            cfg.bevel = 0.026f;
            cfg.uv_tile = {1.0f, 1.0f};
            g.dirty_mesh = true;
        }

        // Inline compact slider helper
        auto gb_slider = [&](u32 sid, f32 sx, f32 sy, f32 sw, std::string_view lbl,
                             f32& val, f32 vmin, f32 vmax, const char* fmt, const Vec4& acc) -> bool {
            const f32 sh = 18.0f * sc;
            const f32 prev = val;
            const bool hov = !uictx.blocked && (uictx.mx >= sx && uictx.mx <= sx + sw &&
                                                uictx.my >= sy && uictx.my <= sy + sh);
            if (hov && uictx.lmb_press) active_slider_id_ = sid;
            if (!uictx.blocked && active_slider_id_ == sid && uictx.lmb_down) {
                const f32 frac = std::clamp((uictx.mx - sx) / std::max(sw, 1.0f), 0.0f, 1.0f);
                val = vmin + (vmax - vmin) * frac;
            }
            const f32 frac = std::clamp((val - vmin) / std::max(vmax - vmin, 1e-5f), 0.0f, 1.0f);
            ui.rect_rounded(sx, sy, sw, sh, 3.5f * sc, theme.well,
                            (hov || active_slider_id_ == sid) ? acc : theme.border, 1.0f * sc);
            if (frac > 0.005f) {
                ui.rect_rounded(sx + 1.0f * sc, sy + 1.0f * sc, (sw - 2.0f * sc) * frac, sh - 2.0f * sc,
                                2.5f * sc, renderer::ui_tint(theme.well, acc, 0.42f));
            }
            ui.text(sx + 6.0f * sc, uictx.text_y(sy, sh, 9.5f * sc), lbl, 9.5f * sc, theme.text);
            char vbuf[32];
            std::snprintf(vbuf, sizeof(vbuf), fmt, val);
            const f32 vw_t = ui.measure_text(vbuf, 9.5f * sc);
            ui.text(sx + sw - vw_t - 6.0f * sc, uictx.text_y(sy, sh, 9.5f * sc), vbuf, 9.5f * sc, theme.muted_text);
            return std::abs(val - prev) > 1e-5f;
        };

        const f32 cx0 = right_x + 8.0f * sc;
        const f32 cw  = right_w - 16.0f * sc;
        const f32 cw3 = (cw - 10.0f * sc) / 3.0f;
        const f32 cw2 = (cw - 6.0f * sc) * 0.5f;
        f32 cy = ry + 26.0f * sc;

        // Row 1: W, H, D Dimensions (metres)
        if (gb_slider(7901u, cx0, cy, cw3, "Width (X)", cfg.size.x, 0.25f, 6.0f, "%.2fm", nova_orange)) g.dirty_mesh = true;
        if (gb_slider(7902u, cx0 + cw3 + 5.0f * sc, cy, cw3, "Height (Y)", cfg.size.y, 0.25f, 6.0f, "%.2fm", nova_orange)) g.dirty_mesh = true;
        if (gb_slider(7903u, cx0 + (cw3 + 5.0f * sc) * 2.0f, cy, cw3, "Depth (Z)", cfg.size.z, 0.25f, 6.0f, "%.2fm", nova_orange)) g.dirty_mesh = true;
        cy += 22.0f * sc;

        // Row 2: Bevel | UV Tile U | UV Tile V
        if (gb_slider(7904u, cx0, cy, cw3, "Bevel", cfg.bevel, 0.0f, 0.08f, "%.3fm", theme.accent)) g.dirty_mesh = true;
        if (gb_slider(7905u, cx0 + cw3 + 5.0f * sc, cy, cw3, "UV Tile X", cfg.uv_tile.x, 0.25f, 6.0f, "%.2fx", theme.accent)) g.dirty_mesh = true;
        if (gb_slider(7906u, cx0 + (cw3 + 5.0f * sc) * 2.0f, cy, cw3, "UV Tile Y", cfg.uv_tile.y, 0.25f, 6.0f, "%.2fx", theme.accent)) g.dirty_mesh = true;
        cy += 22.0f * sc;

        // Row 3: Grid Density chips (2 / 4 / 8 / 10 / 16) + World-Lock UV toggle
        ui.text(cx0, cy + 3.0f * sc, "Grid:", 9.8f * sc, theme.muted_text);
        const u32 dens_opts[5] = {2u, 4u, 8u, 10u, 16u};
        const f32 dx_start = cx0 + 34.0f * sc;
        for (int di = 0; di < 5; ++di) {
            const std::string dl = std::format("{}x{}", dens_opts[di], dens_opts[di]);
            if (uictx.button_at(dx_start + static_cast<f32>(di) * 39.0f * sc, cy, 35.0f * sc, 18.0f * sc,
                                dl, cfg.grid_density == dens_opts[di], nova_orange, 9.2f)) {
                cfg.grid_density = dens_opts[di];
                g.dirty_maps = true;
            }
        }
        const f32 wlock_x = dx_start + 5.0f * 39.0f * sc + 6.0f * sc;
        const f32 wlock_w = std::max(72.0f * sc, cx0 + cw - wlock_x);
        if (uictx.button_at(wlock_x, cy, wlock_w, 18.0f * sc,
                            cfg.world_lock_uv ? "Metric UV: LOCKED" : "Metric UV: Stretch",
                            cfg.world_lock_uv, theme.positive, 9.2f)) {
            cfg.world_lock_uv = !cfg.world_lock_uv;
            g.dirty_mesh = true;
        }
        cy += 23.0f * sc;

        // Row 4: Damage | Wear
        if (gb_slider(7907u, cx0, cy, cw2, "Damage / Cracks", cfg.damage, 0.0f, 1.0f, "%.2f", theme.danger)) g.dirty_maps = true;
        if (gb_slider(7908u, cx0 + cw2 + 6.0f * sc, cy, cw2, "Wear / Weathering", cfg.wear, 0.0f, 1.0f, "%.2f", theme.warning)) g.dirty_maps = true;
        cy += 22.0f * sc;

        // Row 5: POM Depth | Normal Strength | Seed
        f32 seed_f = static_cast<f32>(cfg.seed);
        if (gb_slider(7909u, cx0, cy, cw3, "POM Depth", cfg.pom_depth, 0.0f, 0.06f, "%.3f", theme.accent)) {
            // Live POM depth affects spawned/selected entities immediately
        }
        if (gb_slider(7910u, cx0 + cw3 + 5.0f * sc, cy, cw3, "Normal", cfg.normal_strength, 0.2f, 2.5f, "%.2fx", theme.accent)) {
            g.dirty_maps = true;
        }
        if (gb_slider(7911u, cx0 + (cw3 + 5.0f * sc) * 2.0f, cy, cw3, "Seed", seed_f, 1.0f, 99.0f, "%.0f", theme.muted_text)) {
            const u32 ns = static_cast<u32>(std::clamp(std::round(seed_f), 1.0f, 99.0f));
            if (ns != cfg.seed) { cfg.seed = ns; g.dirty_maps = true; }
        }
        cy += 22.0f * sc;

        // Row 6: NOVA Identity Toggles (Orange Accents | Crosshair + | Watermark | Hazard Stripes)
        const f32 tw4 = (cw - 12.0f * sc) / 4.0f;
        if (uictx.button_at(cx0, cy, tw4, 19.0f * sc, "NOVA Orange", cfg.nova_orange_accents, nova_orange, 9.2f)) {
            cfg.nova_orange_accents = !cfg.nova_orange_accents; g.dirty_maps = true;
        }
        if (uictx.button_at(cx0 + (tw4 + 4.0f * sc), cy, tw4, 19.0f * sc, "Crosshair +", cfg.show_crosshair, theme.accent, 9.2f)) {
            cfg.show_crosshair = !cfg.show_crosshair; g.dirty_maps = true;
        }
        if (uictx.button_at(cx0 + (tw4 + 4.0f * sc) * 2.0f, cy, tw4, 19.0f * sc, "Watermark", cfg.show_watermark, theme.accent, 9.2f)) {
            cfg.show_watermark = !cfg.show_watermark; g.dirty_maps = true;
        }
        if (uictx.button_at(cx0 + (tw4 + 4.0f * sc) * 3.0f, cy, tw4, 19.0f * sc, "Hazards", cfg.show_hazard_stripes, nova_orange, 9.2f)) {
            cfg.show_hazard_stripes = !cfg.show_hazard_stripes; g.dirty_maps = true;
        }
        ry += ctrl_h + 7.0f * sc;

        // 4. TILE PREVIEW — 5 Seamless Repeated Tiles with Progressive Variation
        const f32 strip_w = right_w - 16.0f * sc;
        const f32 strip_h = std::clamp(strip_w / 5.0f, 56.0f * sc, 118.0f * sc);
        const f32 tile_card_h = strip_h + 30.0f * sc;
        ui.rect_rounded(right_x, ry, right_w, tile_card_h, 6.0f * sc, theme.card, theme.border, 1.0f * sc);
        ui.rect(right_x + 8.0f * sc, ry + 7.0f * sc, 2.5f * sc, 12.0f * sc, nova_orange);
        ui.text(right_x + 15.0f * sc, ry + 6.0f * sc, "Tile Preview  —  5x Seamless Repetition & Progressive Wear", 10.5f * sc, theme.text);
        if (g.tex_tile_preview.valid()) {
            ui.textured_rect(right_x + 8.0f * sc, ry + 23.0f * sc, strip_w, strip_h, g.tex_tile_preview);
            ui.rect_outline(right_x + 8.0f * sc, ry + 23.0f * sc, strip_w, strip_h, 1.0f * sc, theme.border_strong);
        }

        uictx.end_floating_window(win_grid_box_studio_);
    }
