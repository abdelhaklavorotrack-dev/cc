// ============================================================================
// NOVA STUDIO 1.0 — SMART CONTEXTUAL BUILDING TOOL (SGB TOOL)
// ArchViz-Grade Procedural PBR Materials (512x512 Concrete / Sandstone / Wood / Metal)
// + Exact Ear-Clipped Footprints + Watertight Openings + Live Scroll Sizing
// ============================================================================

    int sgb_find_entity_by_guid(u64 guid) const noexcept {
        if (guid == 0u) return -1;
        for (usize i = 0; i < entities.size(); ++i) {
            if (entities[i].guid == guid) return static_cast<int>(i);
        }
        return -1;
    }

    bool is_sgb_entity(const CraftEntity& ent) const noexcept {
        const u64 g = ent.guid;
        if (g == 0u) return false;
        return g == sgb_guid_foundations_ || g == sgb_guid_walls_ ||
               g == sgb_guid_roof_ || g == sgb_guid_inserts_ || g == sgb_guid_props_;
    }

    // Generates a seamless 512x512 Architectural PBR Texture Set (Albedo + Tangent Normal + glTF ORM)
    renderer::MaterialId build_sgb_pbr_texture_material(renderer::WorldRenderer& world,
                                                        u8 kind, // 0=Concrete, 1=Sandstone, 2=Timber, 3=Steel
                                                        rhi::TextureHandle& slot_alb,
                                                        rhi::TextureHandle& slot_nrm,
                                                        rhi::TextureHandle& slot_orm) {
        constexpr u32 kSize = 512u;
        auto hash2 = [](i32 x, i32 y) -> f32 {
            u32 h = static_cast<u32>(x) * 374761393u + static_cast<u32>(y) * 668265263u;
            h = (h ^ (h >> 13u)) * 1274126177u;
            return static_cast<f32>(h ^ (h >> 16u)) / 4294967295.0f;
        };
        auto vnoise = [&](f32 x, f32 y, i32 period) -> f32 {
            const i32 xi = static_cast<i32>(std::floor(x));
            const i32 yi = static_cast<i32>(std::floor(y));
            const f32 fx = x - static_cast<f32>(xi);
            const f32 fy = y - static_cast<f32>(yi);
            const f32 ux = fx * fx * (3.0f - 2.0f * fx);
            const f32 uy = fy * fy * (3.0f - 2.0f * fy);
            auto wrap = [&](i32 c) { return ((c % period) + period) % period; };
            const i32 x0 = wrap(xi), x1 = wrap(xi + 1);
            const i32 y0 = wrap(yi), y1 = wrap(yi + 1);
            const f32 a = hash2(x0, y0), b = hash2(x1, y0);
            const f32 c = hash2(x0, y1), d = hash2(x1, y1);
            return (a * (1.0f - ux) + b * ux) * (1.0f - uy) + (c * (1.0f - ux) + d * ux) * uy;
        };
        auto fbm = [&](f32 u, f32 v) -> f32 {
            return 0.50f * vnoise(u * 8.0f,  v * 8.0f,  8)
                 + 0.25f * vnoise(u * 16.0f, v * 16.0f, 16)
                 + 0.15f * vnoise(u * 32.0f, v * 32.0f, 32)
                 + 0.10f * vnoise(u * 64.0f, v * 64.0f, 64);
        };

        std::vector<f32> height(static_cast<usize>(kSize) * kSize, 0.5f);
        std::vector<f32> rough(static_cast<usize>(kSize) * kSize, 0.75f);
        std::vector<f32> ao_v(static_cast<usize>(kSize) * kSize, 1.0f);
        std::vector<Vec3> alb(static_cast<usize>(kSize) * kSize, {0.72f, 0.73f, 0.74f});

        for (u32 y = 0; y < kSize; ++y) {
            const f32 v = static_cast<f32>(y) / static_cast<f32>(kSize);
            for (u32 x = 0; x < kSize; ++x) {
                const f32 u = static_cast<f32>(x) / static_cast<f32>(kSize);
                const usize idx = static_cast<usize>(y) * kSize + x;
                const f32 n = fbm(u, v);
                const f32 micro = hash2(static_cast<i32>(x), static_cast<i32>(y));

                if (kind == 0) {
                    // ARCHITECTURAL POURED CONCRETE (Smooth ArchViz Board-Form Panels + Crisp Vertical Joints + Tie-Rod Holes)
                    const f32 px = std::fmod(u * 2.0f, 1.0f);
                    const f32 py = std::fmod(v * 1.0f, 1.0f);
                    const f32 edge_x = std::min(px, 1.0f - px);
                    const f32 edge_y = std::min(py, 1.0f - py);
                    const f32 seam_v = (edge_x < 0.008f) ? 1.0f : 0.0f;
                    const f32 seam_h = (edge_y < 0.005f) ? 0.55f : 0.0f;
                    const f32 seam = std::max(seam_v, seam_h);

                    // Subtle recessed tie-rod cone holes (2 columns x 2 rows per panel)
                    f32 hole = 0.0f;
                    for (f32 hx : {0.18f, 0.82f}) {
                        for (f32 hy : {0.28f, 0.72f}) {
                            const f32 dx = px - hx, dy = py - hy;
                            const f32 d = std::sqrt(dx * dx + dy * dy);
                            if (d < 0.022f) hole = std::max(hole, 1.0f - d / 0.022f);
                        }
                    }
                    const f32 panel_tint = 0.97f + 0.045f * hash2(static_cast<i32>(u * 2.0f), 7);
                    const f32 base_l = (0.68f + 0.09f * n + 0.02f * (micro - 0.5f)) * panel_tint;
                    const f32 dark = 1.0f - 0.28f * seam - 0.36f * hole;
                    alb[idx] = {base_l * 1.01f * dark, base_l * 1.00f * dark, base_l * 0.97f * dark};
                    height[idx] = std::clamp(0.55f + 0.14f * (n - 0.5f) + 0.04f * (micro - 0.5f) - 0.32f * seam - 0.42f * hole, 0.0f, 1.0f);
                    rough[idx] = std::clamp(0.76f + 0.14f * (1.0f - n) + 0.10f * seam, 0.55f, 0.95f);
                    ao_v[idx]  = std::clamp(1.0f - 0.38f * seam - 0.48f * hole - 0.08f * (1.0f - n), 0.42f, 1.0f);
                } else if (kind == 1) {
                    // WARM ASHLAR SANDSTONE: staggered masonry courses + mortar joints
                    const f32 row_f = v * 6.0f;
                    const i32 row_i = static_cast<i32>(row_f);
                    const f32 fy = row_f - std::floor(row_f);
                    const f32 col_f = u * 3.0f + ((row_i & 1) ? 0.5f : 0.0f);
                    const i32 col_i = static_cast<i32>(col_f);
                    const f32 fx = col_f - std::floor(col_f);
                    const f32 mortar = (std::min(fx, 1.0f - fx) < 0.022f || std::min(fy, 1.0f - fy) < 0.035f) ? 1.0f : 0.0f;
                    const f32 stone_v = 0.90f + 0.16f * hash2(col_i % 3, row_i % 6);
                    const Vec3 st_col = Vec3{0.82f, 0.73f, 0.60f} * stone_v * (0.88f + 0.22f * n);
                    const Vec3 m_col{0.55f, 0.52f, 0.47f};
                    alb[idx] = st_col * (1.0f - mortar) + m_col * mortar;
                    height[idx] = std::clamp(0.65f + 0.22f * (n - 0.5f) - 0.52f * mortar, 0.0f, 1.0f);
                    rough[idx] = std::clamp(0.76f + 0.16f * (1.0f - n) + 0.12f * mortar, 0.50f, 0.98f);
                    ao_v[idx]  = std::clamp(1.0f - 0.52f * mortar, 0.35f, 1.0f);
                } else if (kind == 2) {
                    // MODERN HORIZONTAL WARM HONEY OAK PLANKS (matches designer architectural door!)
                    const f32 plank_f = v * 5.0f;
                    const i32 plank_i = static_cast<i32>(plank_f);
                    const f32 fy = plank_f - std::floor(plank_f);
                    const f32 groove = (std::min(fy, 1.0f - fy) < 0.020f) ? 1.0f : 0.0f;
                    const f32 grain = std::sin((v * 32.0f + n * 3.8f) * 3.14159f) * 0.5f + 0.5f;
                    const f32 pv = 0.92f + 0.14f * hash2(13, plank_i % 5);
                    const f32 g_shade = (0.82f + 0.18f * grain) * pv * (1.0f - 0.38f * groove);
                    alb[idx] = {0.64f * g_shade, 0.46f * g_shade, 0.29f * g_shade};
                    height[idx] = std::clamp(0.58f + 0.11f * grain - 0.42f * groove, 0.0f, 1.0f);
                    rough[idx] = std::clamp(0.42f + 0.18f * (1.0f - grain) + 0.22f * groove, 0.28f, 0.88f);
                    ao_v[idx]  = std::clamp(1.0f - 0.44f * groove, 0.40f, 1.0f);
                } else {
                    // BRUSHED INDUSTRIAL STEEL PANELS
                    const f32 px = std::fmod(u * 2.0f, 1.0f);
                    const f32 py = std::fmod(v * 2.0f, 1.0f);
                    const f32 seam = (std::min(px, 1.0f - px) < 0.010f || std::min(py, 1.0f - py) < 0.010f) ? 1.0f : 0.0f;
                    const f32 brush = 0.92f + 0.12f * vnoise(u * 4.0f, v * 64.0f, 64);
                    const f32 l = 0.30f * brush * (1.0f - 0.35f * seam);
                    alb[idx] = {l * 0.94f, l * 0.98f, l * 1.05f};
                    height[idx] = std::clamp(0.55f + 0.06f * (brush - 0.95f) - 0.35f * seam, 0.0f, 1.0f);
                    rough[idx] = std::clamp(0.32f + 0.16f * (1.0f - n) + 0.22f * seam, 0.18f, 0.85f);
                    ao_v[idx]  = std::clamp(1.0f - 0.42f * seam, 0.40f, 1.0f);
                }
            }
        }

        renderer::ImageData img_alb{kSize, kSize, std::vector<u8>(static_cast<usize>(kSize) * kSize * 4u)};
        renderer::ImageData img_nrm{kSize, kSize, std::vector<u8>(static_cast<usize>(kSize) * kSize * 4u)};
        renderer::ImageData img_orm{kSize, kSize, std::vector<u8>(static_cast<usize>(kSize) * kSize * 4u)};
        auto to_u8 = [](f32 x) -> u8 { return static_cast<u8>(std::clamp(std::round(x * 255.0f), 0.0f, 255.0f)); };
        const f32 bump = (kind == 1) ? 5.2f : (kind == 0 ? 3.8f : 3.2f);
        const u8 met_b = (kind == 3) ? 195u : 4u;

        for (u32 y = 0; y < kSize; ++y) {
            const u32 ym = (y + kSize - 1u) & (kSize - 1u);
            const u32 yp = (y + 1u) & (kSize - 1u);
            for (u32 x = 0; x < kSize; ++x) {
                const u32 xm = (x + kSize - 1u) & (kSize - 1u);
                const u32 xp = (x + 1u) & (kSize - 1u);
                const usize idx = static_cast<usize>(y) * kSize + x;
                const usize px = idx * 4u;
                const f32 dx = (height[static_cast<usize>(y) * kSize + xp] - height[static_cast<usize>(y) * kSize + xm]) * bump;
                const f32 dy = (height[static_cast<usize>(yp) * kSize + x] - height[static_cast<usize>(ym) * kSize + x]) * bump;
                const Vec3 n = math::normalize(Vec3{-dx, -dy, 1.0f});

                img_alb.rgba[px + 0] = to_u8(alb[idx].x);
                img_alb.rgba[px + 1] = to_u8(alb[idx].y);
                img_alb.rgba[px + 2] = to_u8(alb[idx].z);
                img_alb.rgba[px + 3] = 255u;

                img_nrm.rgba[px + 0] = to_u8(n.x * 0.5f + 0.5f);
                img_nrm.rgba[px + 1] = to_u8(n.y * 0.5f + 0.5f);
                img_nrm.rgba[px + 2] = to_u8(n.z * 0.5f + 0.5f);
                img_nrm.rgba[px + 3] = 255u;

                img_orm.rgba[px + 0] = to_u8(ao_v[idx]);
                img_orm.rgba[px + 1] = to_u8(rough[idx]);
                img_orm.rgba[px + 2] = met_b;
                img_orm.rgba[px + 3] = 255u;
            }
        }

        world.retire_texture(slot_alb);
        world.retire_texture(slot_nrm);
        world.retire_texture(slot_orm);
        slot_alb = world.upload_texture(img_alb, true, false);
        slot_nrm = world.upload_texture(img_nrm, false, true);
        slot_orm = world.upload_texture(img_orm, false, false);

        renderer::PbrMaterial pm{};
        pm.base_color = slot_alb;
        pm.normal = slot_nrm;
        pm.metallic_roughness = slot_orm;
        pm.occlusion = slot_orm;
        pm.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f};
        pm.metallic = 1.0f;
        pm.roughness = 1.0f;
        pm.normal_scale = 1.15f;
        pm.occlusion_strength = 0.85f;
        if (kind == 2) { pm.clearcoat_factor = 0.14f; pm.clearcoat_roughness = 0.30f; }
        return world.add_material(pm);
    }

    void ensure_sgb_materials(renderer::WorldRenderer& world) {
        const u8 st = static_cast<u8>(sgb_bp_.cfg.style);
        if (sgb_mat_wall_.valid() && sgb_cached_style_ == st) return;
        sgb_cached_style_ = st;

        sgb_mat_wall_ = build_sgb_pbr_texture_material(world, st, sgb_tex_wall_alb_, sgb_tex_wall_nrm_, sgb_tex_wall_orm_);

        if (!sgb_mat_wood_.valid()) {
            sgb_mat_wood_ = build_sgb_pbr_texture_material(world, 2u, sgb_tex_wood_alb_, sgb_tex_wood_nrm_, sgb_tex_wood_orm_);
        }
        auto make_solid = [&](Vec3 col, f32 rough, f32 metal, f32 clearcoat = 0.0f) -> renderer::MaterialId {
            renderer::PbrMaterial pm{};
            pm.base_color_factor = {col.x, col.y, col.z, 1.0f};
            pm.roughness = rough;
            pm.metallic = metal;
            pm.clearcoat_factor = clearcoat;
            pm.clearcoat_roughness = 0.25f;
            return world.add_material(pm);
        };
        if (!sgb_mat_found_.valid())    sgb_mat_found_    = make_solid({0.64f, 0.63f, 0.61f}, 0.82f, 0.0f);
        if (!sgb_mat_roof_.valid())     sgb_mat_roof_     = make_solid({0.68f, 0.67f, 0.65f}, 0.78f, 0.0f);
        if (!sgb_mat_frame_.valid())    sgb_mat_frame_    = make_solid({0.11f, 0.12f, 0.13f}, 0.36f, 0.82f);
        if (!sgb_mat_foliage_.valid())  sgb_mat_foliage_  = make_solid({0.20f, 0.36f, 0.14f}, 0.68f, 0.0f);
        if (!sgb_mat_ceramic_.valid())  sgb_mat_ceramic_  = make_solid({0.74f, 0.73f, 0.71f}, 0.52f, 0.0f, 0.12f);

        if (!sgb_mat_glass_.valid()) {
            renderer::PbrMaterial gm{};
            gm.base_color_factor = {0.90f, 0.94f, 0.97f, 0.22f};
            gm.roughness = 0.03f;
            gm.metallic = 0.0f;
            gm.ior = 1.52f;
            gm.transmission_factor = 0.92f;
            gm.alpha_blend = true;
            gm.double_sided = true;
            sgb_mat_glass_ = world.add_material(gm);
        }
        if (!sgb_mat_emissive_.valid()) {
            renderer::PbrMaterial em{};
            em.base_color_factor = {1.0f, 0.96f, 0.86f, 1.0f};
            em.emissive_factor = {14.0f, 10.5f, 5.5f};
            em.roughness = 0.16f;
            sgb_mat_emissive_ = world.add_material(em);
        }
    }

    void sgb_upsert_mesh_entity(renderer::WorldRenderer& world,
                                u64& guid_ref,
                                const char* name,
                                renderer::PolyMesh&& pm,
                                const std::vector<renderer::MaterialId>& slot_mats,
                                const std::vector<Vec4>& slot_cols,
                                Vec2 uv_tile = {1.0f, 1.0f},
                                bool casts_shadow = true) {
        int idx = sgb_find_entity_by_guid(guid_ref);
        if (pm.empty()) {
            if (idx >= 0) entities[static_cast<usize>(idx)].visible = false;
            return;
        }
        if (idx < 0) {
            CraftEntity e;
            e.name = name;
            e.kind = EntityKind::Mesh;
            e.position = {0.0f, 0.0f, 0.0f};
            e.scale = {1.0f, 1.0f, 1.0f};
            e.casts_shadow = casts_shadow;
            e.has_collider = false;
            e.tag = "Architecture";
            e.layer = "Props";
            guid_ref = ensure_entity_guid(e);
            entities.push_back(std::move(e));
            idx = static_cast<int>(entities.size()) - 1;
        }
        CraftEntity& ent = entities[static_cast<usize>(idx)];
        ent.visible = true;
        ent.uv_tile = uv_tile;
        ent.poly_mesh = std::move(pm);
        ent.poly_slot_materials = slot_mats;
        ent.poly_slot_colors = slot_cols;
        ent.material = slot_mats.empty() ? renderer::MaterialId{} : slot_mats[0];
        sync_poly_mesh_to_gpu(ent, world);
    }

    void sgb_push_undo() {
        sgb_undo_stack_.push_back(sgb_bp_);
        if (sgb_undo_stack_.size() > 48u) {
            sgb_undo_stack_.erase(sgb_undo_stack_.begin());
        }
        sgb_redo_stack_.clear();
    }

    bool sgb_undo(renderer::WorldRenderer& world) {
        if (sgb_undo_stack_.empty()) return false;
        sgb_redo_stack_.push_back(sgb_bp_);
        sgb_bp_ = std::move(sgb_undo_stack_.back());
        sgb_undo_stack_.pop_back();
        if (!sgb_bp_.closed) {
            sgb_mode_ = SgbSubMode::DrawFootprint;
        }
        sgb_rebuild_building(world);
        toast(std::format("SGB Undo ({} steps left)", sgb_undo_stack_.size()));
        return true;
    }

    bool sgb_redo(renderer::WorldRenderer& world) {
        if (sgb_redo_stack_.empty()) return false;
        sgb_undo_stack_.push_back(sgb_bp_);
        sgb_bp_ = std::move(sgb_redo_stack_.back());
        sgb_redo_stack_.pop_back();
        sgb_rebuild_building(world);
        toast(std::format("SGB Redo ({} steps left)", sgb_redo_stack_.size()));
        return true;
    }

    void sgb_reset_all_buildings() {
        sgb_guid_foundations_ = 0u;
        sgb_guid_walls_       = 0u;
        sgb_guid_roof_        = 0u;
        sgb_guid_inserts_     = 0u;
        sgb_guid_props_       = 0u;
        sgb_light_guids_.clear();
        sgb_finalized_bps_.clear();
        sgb_bp_.nodes.clear();
        sgb_bp_.openings.clear();
        sgb_bp_.props.clear();
        sgb_bp_.closed = false;
        sgb_undo_stack_.clear();
        sgb_redo_stack_.clear();
        sgb_building_counter_ = 1u;
    }

    void sgb_finalize_and_new(bool notify = true) {
        const bool had_building = !sgb_bp_.nodes.empty();
        if (had_building) {
            sgb_finalized_bps_.push_back(sgb_bp_);
        }
        // Detach current building's GUIDs so it stays permanently baked & independent in the scene!
        sgb_guid_foundations_ = 0u;
        sgb_guid_walls_       = 0u;
        sgb_guid_roof_        = 0u;
        sgb_guid_inserts_     = 0u;
        sgb_guid_props_       = 0u;
        sgb_light_guids_.clear();
        if (had_building) {
            ++sgb_building_counter_;
        }
        sgb_bp_.nodes.clear();
        sgb_bp_.openings.clear();
        sgb_bp_.props.clear();
        sgb_bp_.closed = false;
        sgb_undo_stack_.clear();
        sgb_redo_stack_.clear();
        sgb_mode_ = SgbSubMode::DrawFootprint;
        if (notify) {
            if (had_building) {
                toast(std::format("SGB: Building #{:02d} finalized! Ready to build #{:02d} anywhere.",
                                  sgb_building_counter_ - 1u, sgb_building_counter_));
            } else {
                toast("SGB: Click ground to draw footprint (Enter: Close | Backspace/Ctrl+Z: Undo)");
            }
        }
    }

    void sgb_rebuild_building(renderer::WorldRenderer& world) {
        ensure_sgb_materials(world);
        const std::string pfx = std::format("SGB_B{:02d}_", sgb_building_counter_);

        sgb_upsert_mesh_entity(world, sgb_guid_foundations_, (pfx + "Foundations").c_str(),
                               renderer::build_building_foundations(sgb_bp_),
                               {sgb_mat_found_}, {{1, 1, 1, 0}}, {0.5f, 0.5f});

        sgb_upsert_mesh_entity(world, sgb_guid_walls_, (pfx + "Walls").c_str(),
                               renderer::build_building_walls(sgb_bp_),
                               {sgb_mat_wall_}, {{1, 1, 1, 0}}, {0.42f, 0.42f});

        sgb_upsert_mesh_entity(world, sgb_guid_roof_, (pfx + "Roof").c_str(),
                               renderer::build_building_roof(sgb_bp_),
                               {sgb_mat_roof_}, {{1, 1, 1, 0}}, {0.5f, 0.5f});

        sgb_upsert_mesh_entity(world, sgb_guid_inserts_, (pfx + "Openings").c_str(),
                               renderer::build_building_inserts(sgb_bp_),
                               {sgb_mat_frame_, sgb_mat_glass_, sgb_mat_wood_, sgb_mat_ceramic_},
                               {{1, 1, 1, 0}, {1, 1, 1, 0}, {1, 1, 1, 0}, {1, 1, 1, 0}}, {1.0f, 1.0f});

        std::vector<Vec3> sconce_lights;
        sgb_upsert_mesh_entity(world, sgb_guid_props_, (pfx + "Props").c_str(),
                               renderer::build_building_props(sgb_bp_, &sconce_lights),
                               {sgb_mat_frame_, sgb_mat_emissive_, sgb_mat_foliage_, sgb_mat_ceramic_},
                               {{1, 1, 1, 0}, {1, 1, 1, 0}, {1, 1, 1, 0}, {1, 1, 1, 0}}, {1.0f, 1.0f});

        // Sync real-time warm golden PointLights for Coach Wall Sconces!
        for (usize li = 0; li < sconce_lights.size(); ++li) {
            if (li >= sgb_light_guids_.size()) {
                CraftEntity le;
                le.name = std::format("{}SconceLight_{:02d}", pfx, static_cast<int>(li) + 1);
                le.kind = EntityKind::PointLight;
                le.light->color = {1.0f, 0.76f, 0.40f};
                le.light->intensity = 42.0f;
                le.light->radius = 6.0f;
                le.position = sconce_lights[li];
                sgb_light_guids_.push_back(ensure_entity_guid(le));
                entities.push_back(std::move(le));
            } else {
                const int eidx = sgb_find_entity_by_guid(sgb_light_guids_[li]);
                if (eidx >= 0) {
                    entities[static_cast<usize>(eidx)].visible = true;
                    entities[static_cast<usize>(eidx)].position = sconce_lights[li];
                    entities[static_cast<usize>(eidx)].light->color = {1.0f, 0.76f, 0.40f};
                    entities[static_cast<usize>(eidx)].light->intensity = 42.0f;
                    entities[static_cast<usize>(eidx)].light->radius = 6.0f;
                }
            }
        }
        for (usize li = sconce_lights.size(); li < sgb_light_guids_.size(); ++li) {
            const int eidx = sgb_find_entity_by_guid(sgb_light_guids_[li]);
            if (eidx >= 0) entities[static_cast<usize>(eidx)].visible = false;
        }
        scene_dirty = true;
        world.invalidate_shadows();
    }

    f32 sgb_floors_f_ = 1.0f;     // slider mirror of sgb_bp_.cfg.floors
    u32 sgb_gen_seed_ = 0x51A7u;  // advances on every "Generate Building"

    // One-click building: random footprint (rectangle / L / T / U), storeys, style, roof, windows, door and lanterns.
    void sgb_generate_building(renderer::WorldRenderer& world, const Vec3& center) {
        if (!sgb_bp_.nodes.empty()) sgb_finalize_and_new(false);
        sgb_push_undo();
        sgb_gen_seed_ = sgb_gen_seed_ * 1664525u + 1013904223u;
        const f32 snap = std::max(sgb_bp_.cfg.snap_step, 0.05f);
        sgb_bp_ = renderer::generate_building(sgb_gen_seed_, {center.x, center.z}, ground_height_at(center.x, center.z), snap);
        sgb_floors_f_ = static_cast<f32>(sgb_bp_.cfg.floors);
        sgb_mode_ = SgbSubMode::InsertWindow;
        sgb_rebuild_building(world);
        const int widx = sgb_find_entity_by_guid(sgb_guid_walls_);
        if (widx >= 0) selected = widx;
        static constexpr const char* kStyleN[4] = {"Concrete", "Sandstone", "Timber", "Steel"};
        static constexpr const char* kRoofN[3] = {"flat", "gable", "hip"};
        toast(std::format("SGB: {} building, {} floor(s), {} roof, {} openings (seed {})",
                          kStyleN[static_cast<u8>(sgb_bp_.cfg.style) & 3u], sgb_bp_.cfg.floors,
                          kRoofN[static_cast<u8>(sgb_bp_.cfg.roof_kind) % 3u], sgb_bp_.openings.size(), sgb_gen_seed_ & 0xFFFFu));
    }

    // Windows on every wall and storey + entry door, following the current style.
    void sgb_auto_windows(renderer::WorldRenderer& world) {
        if (sgb_bp_.nodes.size() < 3u || !sgb_bp_.closed) { toast("SGB: close the footprint first (Enter)"); return; }
        sgb_push_undo();
        sgb_gen_seed_ = sgb_gen_seed_ * 1664525u + 1013904223u;
        sgb_bp_.openings = renderer::auto_place_openings(sgb_bp_, sgb_gen_seed_);
        sgb_rebuild_building(world);
        toast(std::format("SGB: placed {} openings on {} floor(s)", sgb_bp_.openings.size(), sgb_bp_.cfg.floors));
    }

    void sgb_start_new_footprint() {
        sgb_finalize_and_new(true);
    }

    void sgb_spawn_quick_house(renderer::WorldRenderer& world, const Vec3& center) {
        // Automatically preserve any previously built SGB building instead of overwriting it!
        if (!sgb_bp_.nodes.empty()) {
            sgb_finalize_and_new(false);
        }
        sgb_push_undo();
        const f32 snap = std::max(sgb_bp_.cfg.snap_step, 0.05f);
        const f32 gx = std::round(center.x / snap) * snap;
        const f32 gz = std::round(center.z / snap) * snap;
        sgb_bp_.base_y = ground_height_at(gx, gz);
        sgb_bp_.cfg.style = renderer::BuildingStyle::ModernConcrete;
        sgb_bp_.cfg.wall_height = 3.05f;
        sgb_bp_.cfg.foundation_height = 0.36f;
        sgb_bp_.cfg.roof_overhang = 0.52f;
        sgb_bp_.cfg.roof_thickness = 0.28f;

        // Exact Stepped 2-Bay Modern Concrete Pavilion Footprint (Viewer facing +Z from -Z):
        // Wall 0: Projecting RIGHT Picture-Window Bay (x: -3.50 -> +0.15, z: -2.25)
        // Wall 1: Step-back Return (x: +0.15, z: -2.25 -> -1.85)
        // Wall 2: Recessed LEFT Entry Bay (x: +0.15 -> +3.50, z: -1.85)
        // Wall 3..5: Left Side, Back, Right Side
        sgb_bp_.nodes = {
            {gx - 3.50f, gz - 2.25f},
            {gx + 0.15f, gz - 2.25f},
            {gx + 0.15f, gz - 1.85f},
            {gx + 3.50f, gz - 1.85f},
            {gx + 3.50f, gz + 2.10f},
            {gx - 3.50f, gz + 2.10f},
        };
        sgb_bp_.closed = true;
        sgb_bp_.openings = {
            {0u, renderer::OpeningKind::LargeGlass, 0.50f, 0.88f, 2.40f, 1.62f},
            {2u, renderer::OpeningKind::Door,       0.50f, 0.00f, 1.25f, 2.25f},
            {4u, renderer::OpeningKind::Window,     0.70f, 0.88f, 1.90f, 1.50f},
        };
        const f32 fy = sgb_bp_.base_y + sgb_bp_.cfg.foundation_height;
        sgb_bp_.props = {
            // Flanking classic black coach lanterns with warm RT PointLights (Left Entry Bay)
            {2u, renderer::BuildingPropKind::WallSconce,  0.17f, 2.02f, {gx + 0.72f, fy + 2.02f, gz - 1.99f}, {0, 0, -1}, 1.0f},
            {2u, renderer::BuildingPropKind::WallSconce,  0.83f, 2.02f, {gx + 2.93f, fy + 2.02f, gz - 1.99f}, {0, 0, -1}, 1.0f},
            // Flanking sculpted ceramic olive planters resting on the concrete porch landing
            {2u, renderer::BuildingPropKind::PottedPlant, 0.17f, 0.00f, {gx + 0.72f, fy,         gz - 2.38f}, {0, 0, -1}, 0.5f},
            {2u, renderer::BuildingPropKind::PottedPlant, 0.83f, 0.00f, {gx + 2.93f, fy,         gz - 2.38f}, {0, 0, -1}, 0.5f},
            // Wrap-around wrought-iron terrace railing (front + right return on raised concrete plinth)
            {0u, renderer::BuildingPropKind::Railing,     0.50f, 0.00f, {gx - 1.675f, fy,        gz - 3.05f}, {0, 0, -1}, 3.58f},
            {5u, renderer::BuildingPropKind::Railing,     1.00f, 0.00f, {gx - 3.465f, fy,        gz - 2.65f}, {-1, 0, 0}, 0.82f},
        };
        sgb_mode_ = SgbSubMode::InsertWindow;
        sgb_rebuild_building(world);
        const int widx = sgb_find_entity_by_guid(sgb_guid_walls_);
        if (widx >= 0) selected = widx;
        play_spatial_ping({gx, sgb_bp_.base_y + 1.5f, gz}, 0.85f);
        toast("SGB: Built Stepped Modern Concrete Pavilion (Porch Steps + Coach Lanterns + Terrace Railing!)");
    }

    // Handles viewport raycast, footprint drawing, wall cutout preview, scroll sizing, and Smart Inserts palette!
    // Returns true if SGB consumed a viewport click (blocking regular entity picking!).
    bool draw_sgb_viewport_and_palette(renderer::UiOverlay& ui,
                                       renderer::WorldRenderer& world,
                                       const renderer::Camera& cam,
                                       const Mat4& vp,
                                       const platform::Input& input,
                                       const Vec3& rorig,
                                       const Vec3& rdir,
                                       f32 m_x, f32 m_y, f32 m_w, f32 m_h,
                                       f32 mx, f32 my,
                                       bool lmb_press,
                                       f32 sc) {
        if (!sgb_active_ || m_w < 64.0f || m_h < 64.0f) return false;

        bool consumed_click = false;
        const auto& th = renderer::kNovaStudioTheme;
        const Vec4& col_accent = th.accent;
        const Vec4& col_green  = th.positive;
        const Vec4& col_amber  = th.warning;
        const Vec4& col_card   = th.card;
        const Vec4& col_border = th.border;
        const Vec4& col_text   = th.text;
        const Vec4& col_muted  = th.muted_text;
        const Vec4 accent = th.accent_text;
        const Vec4 accent_dim{accent.x, accent.y, accent.z, 0.45f};
        const Vec4 accent_faint{accent.x, accent.y, accent.z, 0.65f};
        const Vec4 accent_hover{accent.x, accent.y, accent.z, 0.50f};
        const Vec4 panel_bg{th.panel.x, th.panel.y, th.panel.z, 0.95f};
        const Vec4 well_bg{th.well.x, th.well.y, th.well.z, 0.90f};

        // 1. Floating "Smart Inserts" Palette at Bottom-Center of Viewport (checked FIRST for pointer_over_ui_!)
        const f32 pal_w = 820.0f * sc;
        const f32 pal_h = 58.0f * sc;
        const f32 pal_x = m_x + (m_w - pal_w) * 0.5f;
        const f32 pal_y = m_y + m_h - pal_h - 14.0f * sc;
        const bool over_pal = (m_w > pal_w + 20.0f * sc) &&
                              (mx >= pal_x && mx <= pal_x + pal_w && my >= pal_y && my <= pal_y + pal_h);
        if (over_pal) pointer_over_ui_ = true;

        auto proj = [&](const Vec3& p, Vec2& out) -> bool {
            const Vec4 clip = vp * Vec4{p.x, p.y, p.z, 1.0f};
            if (clip.w <= 0.05f) return false;
            const f32 inv_w = 1.0f / clip.w;
            out.x = m_x + (clip.x * inv_w * 0.5f + 0.5f) * m_w;
            out.y = m_y + (clip.y * inv_w * 0.5f + 0.5f) * m_h;
            return true;
        };

        const bool in_vp = (mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h);
        const f32 snap = std::max(sgb_bp_.cfg.snap_step, 0.05f);

        // Live scroll-wheel width sizing for Windows / Doors / Railings (when not holding RMB fly-cam)
        if (in_vp && !pointer_over_ui_ && !input.is_down(platform::MouseButton::Right) &&
            sgb_mode_ != SgbSubMode::DrawFootprint && sgb_mode_ != SgbSubMode::PlacePlant) {
            const f32 wh = input.wheel_delta();
            if (std::abs(wh) > 0.05f) {
                sgb_insert_scale_ = std::clamp(sgb_insert_scale_ + (wh > 0.0f ? 0.10f : -0.10f), 0.60f, 2.00f);
            }
        }
        // Backspace undoes the exact last SGB action (node, close, opening, prop, or quick spawn!)
        if (input.was_pressed_or_repeat(platform::Key::Backspace) && (in_vp || over_pal)) {
            if (!sgb_undo(world)) {
                toast("SGB Undo: nothing left to undo on this building");
            }
        }

        // 2. Ground plane intersection for DrawFootprint & PottedPlant
        sgb_hover_ground_valid_ = false;
        if (in_vp && !pointer_over_ui_ && std::abs(rdir.y) > 1e-4f) {
            const f32 gy_plane = sgb_bp_.nodes.empty() ? 0.0f : sgb_bp_.base_y;
            const f32 t = (gy_plane - rorig.y) / rdir.y;
            if (t > 0.1f && t < 180.0f) {
                Vec3 gp = rorig + rdir * t;
                gp.x = std::round(gp.x / snap) * snap;
                gp.z = std::round(gp.z / snap) * snap;
                gp.y = sgb_bp_.nodes.empty() ? ground_height_at(gp.x, gp.z) : sgb_bp_.base_y;

                // Automatic 90-deg orthogonal snap relative to previous node
                if (sgb_mode_ == SgbSubMode::DrawFootprint && !sgb_bp_.nodes.empty() && !sgb_bp_.closed) {
                    const Vec2 prev = sgb_bp_.nodes.back();
                    if (std::abs(gp.x - prev.x) < 0.30f) gp.x = prev.x;
                    if (std::abs(gp.z - prev.y) < 0.30f) gp.z = prev.y;
                }
                sgb_hover_ground_ = gp;
                sgb_hover_ground_valid_ = true;
            }
        }

        // 3. Wall raycast for Smart Inserts
        sgb_hover_wall_ = {};
        if (in_vp && !pointer_over_ui_ && sgb_mode_ != SgbSubMode::DrawFootprint) {
            sgb_hover_wall_ = renderer::raycast_building_walls(sgb_bp_, rorig, rdir);
        }

        // 4. 3D Cyan Guides, Wall-Height Ghost Preview & Cutout Box
        ui.push_clip(m_x, m_y, m_w, m_h);
        const f32 py = sgb_bp_.base_y + 0.04f;
        const f32 wall_y0 = sgb_bp_.base_y + (sgb_bp_.cfg.show_foundations ? sgb_bp_.cfg.foundation_height : 0.0f);

        for (usize i = 0; i < sgb_bp_.nodes.size(); ++i) {
            const Vec2 n0 = sgb_bp_.nodes[i];
            Vec2 s0{};
            if (proj({n0.x, py, n0.y}, s0)) {
                ui.rect_rounded(s0.x - 5.5f * sc, s0.y - 5.5f * sc, 11 * sc, 11 * sc, 5.5f * sc, accent, th.well, 1.3f * sc);
            }
            if (i + 1u < sgb_bp_.nodes.size() || sgb_bp_.closed) {
                const Vec2 n1 = sgb_bp_.nodes[(i + 1u) % sgb_bp_.nodes.size()];
                Vec2 s1{};
                if (proj({n0.x, py, n0.y}, s0) && proj({n1.x, py, n1.y}, s1)) {
                    ui.line(s0.x, s0.y, s1.x, s1.y, 2.4f * sc, accent);
                }
            }
        }

        if (sgb_mode_ == SgbSubMode::DrawFootprint && sgb_hover_ground_valid_) {
            Vec2 sh{}, sh_top{};
            if (proj(sgb_hover_ground_, sh)) {
                ui.rect_rounded(sh.x - 6.5f * sc, sh.y - 6.5f * sc, 13 * sc, 13 * sc, 6.5f * sc,
                                accent_hover, accent, 1.5f * sc);
                if (!sgb_bp_.nodes.empty() && !sgb_bp_.closed) {
                    const Vec2 prev = sgb_bp_.nodes.back();
                    Vec2 sp{}, sp_top{};
                    if (proj({prev.x, py, prev.y}, sp)) {
                        ui.line(sp.x, sp.y, sh.x, sh.y, 2.6f * sc, accent);
                        // 3D ghost wall height preview!
                        const f32 ghost_h = renderer::building_total_wall_height(sgb_bp_.cfg);
                        if (proj({prev.x, wall_y0 + ghost_h, prev.y}, sp_top) &&
                            proj({sgb_hover_ground_.x, wall_y0 + ghost_h, sgb_hover_ground_.z}, sh_top)) {
                            ui.line(sp.x, sp.y, sp_top.x, sp_top.y, 1.5f * sc, accent_dim);
                            ui.line(sh.x, sh.y, sh_top.x, sh_top.y, 1.5f * sc, accent_dim);
                            ui.line(sp_top.x, sp_top.y, sh_top.x, sh_top.y, 1.8f * sc, accent_faint);
                        }
                        const f32 seg_len = std::sqrt((sgb_hover_ground_.x - prev.x) * (sgb_hover_ground_.x - prev.x) +
                                                      (sgb_hover_ground_.z - prev.y) * (sgb_hover_ground_.z - prev.y));
                        const std::string lbl = std::format("{:.2f} m", seg_len);
                        const f32 lx = (sp.x + sh.x) * 0.5f, ly = (sp.y + sh.y) * 0.5f - 20 * sc;
                        ui.rect_rounded(lx - 4 * sc, ly - 2 * sc, ui.measure_text(lbl, 11 * sc) + 8 * sc, 18 * sc, 4 * sc,
                                        well_bg, accent, 1.0f * sc);
                        ui.text(lx, ly + 1 * sc, lbl, 11.0f * sc, accent);
                    }
                }
            }

            if (lmb_press && !pointer_over_ui_) {
                consumed_click = true;
                // If the previous building is already closed, clicking ground starts a brand-new building without overwriting it!
                if (sgb_bp_.closed && !sgb_bp_.nodes.empty()) {
                    sgb_finalize_and_new(false);
                }
                sgb_push_undo();
                if (sgb_bp_.nodes.empty()) {
                    sgb_bp_.base_y = sgb_hover_ground_.y;
                    sgb_bp_.closed = false;
                }
                bool close_loop = false;
                if (sgb_bp_.nodes.size() >= 3u) {
                    const Vec2 f0 = sgb_bp_.nodes[0];
                    const f32 d0 = std::sqrt((sgb_hover_ground_.x - f0.x) * (sgb_hover_ground_.x - f0.x) +
                                             (sgb_hover_ground_.z - f0.y) * (sgb_hover_ground_.z - f0.y));
                    if (d0 < 0.45f) close_loop = true;
                }
                if (close_loop) {
                    sgb_bp_.closed = true;
                    sgb_mode_ = SgbSubMode::InsertWindow;
                    sgb_rebuild_building(world);
                    play_spatial_ping(sgb_hover_ground_, 0.9f);
                    toast("SGB: Footprint closed! Click any wall to insert Windows / Doors / Props.");
                } else {
                    sgb_bp_.nodes.push_back({sgb_hover_ground_.x, sgb_hover_ground_.z});
                    if (sgb_bp_.nodes.size() >= 2u) sgb_rebuild_building(world);
                    play_spatial_ping(sgb_hover_ground_, 0.65f);
                }
            }
            if (input.was_pressed(platform::Key::Enter) && sgb_bp_.nodes.size() >= 3u && !sgb_bp_.closed) {
                sgb_push_undo();
                sgb_bp_.closed = true;
                sgb_mode_ = SgbSubMode::InsertWindow;
                sgb_rebuild_building(world);
                toast("SGB: Building closed & generated!");
            }
        } else if (sgb_hover_wall_.hit) {
            const auto& wh = sgb_hover_wall_;
            const Vec2 a = sgb_bp_.nodes[wh.wall_index];
            const Vec2 b = sgb_bp_.nodes[(wh.wall_index + 1u) % sgb_bp_.nodes.size()];
            const Vec2 d2{b.x - a.x, b.y - a.y};
            const f32 wlen = std::max(0.1f, std::sqrt(d2.x * d2.x + d2.y * d2.y));
            const Vec3 ax_u{d2.x / wlen, 0.0f, d2.y / wlen};
            const Vec3 ax_v{0.0f, 1.0f, 0.0f};

            // Storey under the cursor: windows / glass / sconces go on that floor, doors and railings on the ground.
            const f32 storey_h = std::max(sgb_bp_.cfg.wall_height, 0.5f);
            u32 storey = std::min(static_cast<u32>(std::max(wh.v_height, 0.0f) / storey_h), std::max(sgb_bp_.cfg.floors, 1u) - 1u);
            if (sgb_mode_ == SgbSubMode::InsertDoor || sgb_mode_ == SgbSubMode::PlaceRailing) storey = 0u;
            const f32 v_rel = wh.v_height - static_cast<f32>(storey) * storey_h;
            f32 gw = 1.45f * sgb_insert_scale_, gh = 1.32f, gy0 = 0.90f;
            if (sgb_mode_ == SgbSubMode::InsertDoor)            { gw = 1.15f * sgb_insert_scale_; gh = 2.25f; gy0 = 0.0f; }
            else if (sgb_mode_ == SgbSubMode::InsertLargeGlass) { gw = 2.30f * sgb_insert_scale_; gh = 1.55f; gy0 = 0.68f; }
            else if (sgb_mode_ == SgbSubMode::PlaceSconce)      { gw = 0.24f; gh = 0.30f; gy0 = std::clamp(v_rel - 0.15f, 1.0f, sgb_bp_.cfg.wall_height - 0.35f); }
            else if (sgb_mode_ == SgbSubMode::PlaceRailing)     { gw = 1.90f * sgb_insert_scale_; gh = 0.94f; gy0 = 0.0f; }
            gw = std::min(gw, std::max(0.40f, wlen - 0.32f));
            const f32 storey_y = static_cast<f32>(storey) * storey_h;

            const Vec3 gc = Vec3{a.x, wall_y0 + storey_y + gy0 + 0.5f * gh, a.y} + ax_u * (wh.u_norm * wlen) + wh.normal * 0.04f;
            const Vec3 c0 = gc - ax_u * (0.5f * gw) - ax_v * (0.5f * gh);
            const Vec3 c1 = gc + ax_u * (0.5f * gw) - ax_v * (0.5f * gh);
            const Vec3 c2 = gc + ax_u * (0.5f * gw) + ax_v * (0.5f * gh);
            const Vec3 c3 = gc - ax_u * (0.5f * gw) + ax_v * (0.5f * gh);
            Vec2 p0{}, p1{}, p2{}, p3{}, pc{};
            if (proj(c0, p0) && proj(c1, p1) && proj(c2, p2) && proj(c3, p3)) {
                ui.line(p0.x, p0.y, p1.x, p1.y, 2.8f * sc, accent);
                ui.line(p1.x, p1.y, p2.x, p2.y, 2.8f * sc, accent);
                ui.line(p2.x, p2.y, p3.x, p3.y, 2.8f * sc, accent);
                ui.line(p3.x, p3.y, p0.x, p0.y, 2.8f * sc, accent);
                ui.line(p0.x, p0.y, p2.x, p2.y, 1.0f * sc, accent_dim);
                ui.line(p1.x, p1.y, p3.x, p3.y, 1.0f * sc, accent_dim);
            }
            if (proj(gc + ax_v * (0.5f * gh + 0.14f), pc)) {
                const std::string dim = std::format("{:.2f}m x {:.2f}m (Scroll: Width)", gw, gh);
                const f32 dw = ui.measure_text(dim, 10.5f * sc) + 12 * sc;
                ui.rect_rounded(pc.x - dw * 0.5f, pc.y - 16 * sc, dw, 18 * sc, 4 * sc, well_bg, accent, 1.0f * sc);
                ui.text(pc.x - dw * 0.5f + 6 * sc, pc.y - 13 * sc, dim, 10.5f * sc, accent);
            }

            if (lmb_press && !pointer_over_ui_) {
                consumed_click = true;
                sgb_push_undo();
                if (sgb_mode_ == SgbSubMode::InsertWindow || sgb_mode_ == SgbSubMode::InsertDoor || sgb_mode_ == SgbSubMode::InsertLargeGlass) {
                    const renderer::OpeningKind okind = (sgb_mode_ == SgbSubMode::InsertDoor) ? renderer::OpeningKind::Door
                                                      : (sgb_mode_ == SgbSubMode::InsertLargeGlass) ? renderer::OpeningKind::LargeGlass
                                                      : renderer::OpeningKind::Window;
                    sgb_bp_.openings.push_back({wh.wall_index, okind, wh.u_norm, gy0, gw, gh, storey});
                    sgb_rebuild_building(world);
                    play_spatial_ping(wh.point, 0.85f);
                    toast("SGB: Cut opening & snapped architectural insert!");
                } else if (sgb_mode_ == SgbSubMode::PlaceSconce) {
                    sgb_bp_.props.push_back({wh.wall_index, renderer::BuildingPropKind::WallSconce, wh.u_norm, storey_y + gy0 + 0.15f, wh.point, wh.normal, 0.4f});
                    sgb_rebuild_building(world);
                    play_spatial_ping(wh.point, 0.9f);
                    toast("SGB: Placed Architectural Wall Sconce + RT PointLight!");
                } else if (sgb_mode_ == SgbSubMode::PlaceRailing) {
                    const f32 ry = sgb_bp_.base_y + (sgb_bp_.cfg.show_foundations ? sgb_bp_.cfg.foundation_height : 0.0f);
                    const Vec3 rp = Vec3{a.x, ry, a.y} + ax_u * (wh.u_norm * wlen) + wh.normal * (0.5f * sgb_bp_.cfg.wall_thickness + 0.68f);
                    sgb_bp_.props.push_back({wh.wall_index, renderer::BuildingPropKind::Railing, wh.u_norm, 0.0f, rp, wh.normal, gw});
                    sgb_rebuild_building(world);
                    play_spatial_ping(rp, 0.8f);
                    toast("SGB: Placed Wrought-Iron Terrace Railing + Concrete Plinth!");
                }
            }
        } else if (sgb_mode_ == SgbSubMode::PlacePlant && sgb_hover_ground_valid_) {
            Vec2 sh{};
            if (proj(sgb_hover_ground_, sh)) {
                ui.rect_rounded(sh.x - 9 * sc, sh.y - 9 * sc, 18 * sc, 18 * sc, 9 * sc,
                                {0.20f, 0.82f, 0.45f, 0.40f}, col_green, 1.5f * sc);
            }
            if (lmb_press && !pointer_over_ui_) {
                consumed_click = true;
                sgb_push_undo();
                const Vec3 pp{sgb_hover_ground_.x, sgb_bp_.base_y, sgb_hover_ground_.z};
                sgb_bp_.props.push_back({0u, renderer::BuildingPropKind::PottedPlant, 0.5f, 0.0f, pp, {0, 0, 1}, 0.5f});
                sgb_rebuild_building(world);
                play_spatial_ping(pp, 0.75f);
                toast("SGB: Placed Ceramic Planter!");
            }
        }
        ui.pop_clip();

        // 5. Render Floating "Smart Inserts" Palette
        if (m_w > pal_w + 20.0f * sc) {
            ui.rect_rounded(pal_x, pal_y, pal_w, pal_h, 10.0f * sc, panel_bg, accent, 1.2f * sc);
            ui.text(pal_x + 12.0f * sc, pal_y + 5.0f * sc,
                    std::format("Smart Inserts  |  Building #{:02d}   (Scroll: Width | Ctrl+Z / Backspace: Undo | Enter: Close)",
                                sgb_building_counter_),
                    10.2f * sc, accent);

            struct PalBtn { const char* lbl; SgbSubMode m; Vec4 col; };
            const PalBtn btns[7] = {
                {"Draw Path",  SgbSubMode::DrawFootprint,    accent},
                {"Window",     SgbSubMode::InsertWindow,     col_accent},
                {"Door",       SgbSubMode::InsertDoor,       col_amber},
                {"Glass Wall", SgbSubMode::InsertLargeGlass, accent},
                {"Sconce",     SgbSubMode::PlaceSconce,      col_amber},
                {"Railing",    SgbSubMode::PlaceRailing,     col_muted},
                {"Planter",    SgbSubMode::PlacePlant,       col_green},
            };
            const f32 bx0 = pal_x + 10.0f * sc;
            const f32 by0 = pal_y + 23.0f * sc;
            const f32 bw = 76.0f * sc;
            const f32 bh = 26.0f * sc;
            for (int i = 0; i < 7; ++i) {
                const f32 bx = bx0 + static_cast<f32>(i) * (bw + 4.0f * sc);
                const bool act = (sgb_mode_ == btns[i].m);
                const bool hov = (mx >= bx && mx <= bx + bw && my >= by0 && my <= by0 + bh);
                const Vec4 bg = act ? renderer::ui_tint(col_card, btns[i].col, 0.38f)
                                    : (hov ? renderer::ui_tint(col_card, btns[i].col, 0.18f) : col_card);
                ui.rect_rounded(bx, by0, bw, bh, 5.0f * sc, bg, act ? btns[i].col : col_border, 1.1f * sc);
                ui.text(bx + 7.0f * sc, by0 + 6.5f * sc, btns[i].lbl, 10.5f * sc, act ? col_text : col_muted);
                if (hov && lmb_press) {
                    sgb_mode_ = btns[i].m;
                    consumed_click = true;
                }
            }
            // Undo button on palette
            const f32 ux = bx0 + 7.0f * (bw + 4.0f * sc) + 4.0f * sc;
            const f32 uw = 54.0f * sc;
            const bool uhov = (mx >= ux && mx <= ux + uw && my >= by0 && my <= by0 + bh);
            ui.rect_rounded(ux, by0, uw, bh, 5.0f * sc,
                            uhov ? renderer::ui_tint(col_card, col_amber, 0.34f) : renderer::ui_tint(col_card, col_amber, 0.16f),
                            col_amber, 1.1f * sc);
            ui.text(ux + 10.0f * sc, by0 + 6.5f * sc, "Undo", 10.5f * sc, col_text);
            if (uhov && lmb_press) {
                (void)sgb_undo(world);
                consumed_click = true;
            }
            // Finish & New Building button (bakes current building permanently & moves to next!)
            const f32 fx = ux + uw + 4.0f * sc;
            const f32 fw = 92.0f * sc;
            const bool fhov = (mx >= fx && mx <= fx + fw && my >= by0 && my <= by0 + bh);
            ui.rect_rounded(fx, by0, fw, bh, 5.0f * sc,
                            fhov ? renderer::ui_tint(col_card, accent, 0.38f) : renderer::ui_tint(col_card, accent, 0.20f),
                            accent, 1.1f * sc);
            ui.text(fx + 8.0f * sc, by0 + 6.5f * sc, "Finish & New", 10.5f * sc, col_text);
            if (fhov && lmb_press) {
                sgb_finalize_and_new(true);
                consumed_click = true;
            }
            // Quick 6x5m Pavilion button (auto-finalizes previous building -> zero overlap!)
            const f32 qx = fx + fw + 4.0f * sc;
            const f32 qw = pal_x + pal_w - qx - 10.0f * sc;
            const bool qhov = (mx >= qx && mx <= qx + qw && my >= by0 && my <= by0 + bh);
            ui.rect_rounded(qx, by0, qw, bh, 5.0f * sc,
                            qhov ? renderer::ui_tint(col_card, col_green, 0.34f) : renderer::ui_tint(col_card, col_green, 0.20f),
                            col_green, 1.1f * sc);
            ui.text(qx + 8.0f * sc, by0 + 6.5f * sc, "Generate", 10.5f * sc, col_text);
            if (qhov && lmb_press) {
                const Vec3 fwd = math::normalize(cam.target - cam.position);
                sgb_generate_building(world, cam.position + Vec3{fwd.x, 0.0f, fwd.z} * 14.0f);
                consumed_click = true;
            }
        }
        return consumed_click;
    }

    // Draws SGB Tool Settings inside the right Inspector panel
    void draw_sgb_inspector_panel(renderer::UiOverlay& ui,
                                  renderer::WorldRenderer& world,
                                  f32 ix, f32& iy, f32 iw, f32 sc,
                                  const Vec4& col_accent, const Vec4& col_green, const Vec4& col_amber,
                                  const Vec4& col_card, const Vec4& col_border, const Vec4& col_muted,
                                  const auto& btn, const auto& slider, const renderer::UiTheme& theme) {
        const f32 sh_row = 22.0f * sc;
        ui.rect(ix, iy, iw, 1.2f * sc, col_border);
        iy += 10 * sc;
        ui.text(ix, iy, "SGB Tool Settings", theme.font_body * sc, theme.accent);
        ui.text(ix + iw - 116 * sc, iy + 2 * sc,
                std::format("{} nodes | {} ops", sgb_bp_.nodes.size(), sgb_bp_.openings.size()),
                theme.font_caption * sc, col_muted);
        iy += 22 * sc;

        bool dirty = false;
        if (slider(6501, ix, iy, iw, sh_row, "Wall Height",   sgb_bp_.cfg.wall_height,    2.20f, 6.00f, col_accent, "%.2f m")) dirty = true;
        iy += sh_row + 5 * sc;
        if (slider(6502, ix, iy, iw, sh_row, "Wall Thick",    sgb_bp_.cfg.wall_thickness, 0.14f, 0.60f, col_green,  "%.2f m")) dirty = true;
        iy += sh_row + 5 * sc;
        if (slider(6503, ix, iy, iw, sh_row, "Roof Overhang", sgb_bp_.cfg.roof_overhang,  0.00f, 1.20f, col_amber,  "%.2f m")) dirty = true;
        iy += sh_row + 5 * sc;
        if (slider(6504, ix, iy, iw, sh_row, "Snap Grid",     sgb_bp_.cfg.snap_step,      0.10f, 1.00f, col_muted,  "%.2f m")) {}
        iy += sh_row + 5 * sc;
        if (slider(6505, ix, iy, iw, sh_row, "Insert Width",  sgb_insert_scale_,          0.60f, 2.00f, col_accent, "%.2fx")) {}
        iy += sh_row + 5 * sc;
        sgb_floors_f_ = static_cast<f32>(std::max(sgb_bp_.cfg.floors, 1u));
        if (slider(6516, ix, iy, iw, sh_row, "Floors", sgb_floors_f_, 1.0f, 8.0f, col_accent, "%.0f")) {
            const u32 nf = static_cast<u32>(std::clamp(std::round(sgb_floors_f_), 1.0f, 8.0f));
            if (nf != sgb_bp_.cfg.floors) {
                sgb_bp_.cfg.floors = nf;
                for (auto& op : sgb_bp_.openings) op.floor = std::min(op.floor, nf - 1u);
                dirty = true;
            }
        }
        iy += sh_row + 8 * sc;

        // Roof shape
        ui.text(ix, iy, "Roof", theme.font_caption * sc, col_muted);
        iy += 16 * sc;
        {
            const f32 r3_gap = 4.0f * sc;
            const f32 r3_w = (iw - r3_gap * 2.0f) / 3.0f;
            static constexpr const char* kRoofs[3] = {"Flat", "Gable", "Hip"};
            for (u8 ri = 0; ri < 3; ++ri) {
                if (btn(ix + (r3_w + r3_gap) * static_cast<f32>(ri), iy, r3_w, 22 * sc, kRoofs[ri],
                        static_cast<u8>(sgb_bp_.cfg.roof_kind) == ri, col_amber, theme.font_caption)) {
                    sgb_bp_.cfg.roof_kind = static_cast<renderer::RoofKind>(ri);
                    dirty = true;
                }
            }
            iy += 26 * sc;
            if (sgb_bp_.cfg.roof_kind != renderer::RoofKind::Flat) {
                if (slider(6517, ix, iy, iw, sh_row, "Roof Pitch", sgb_bp_.cfg.roof_pitch_deg, 10.0f, 55.0f, col_amber, "%.0f deg")) dirty = true;
                iy += sh_row + 6 * sc;
            }
        }

        // Automatic
        {
            const f32 a2_w = (iw - 6.0f * sc) * 0.5f;
            if (btn(ix, iy, a2_w, 24 * sc, "Auto Windows", false, col_accent, theme.font_caption)) {
                sgb_auto_windows(world);
            }
            if (btn(ix + a2_w + 6 * sc, iy, a2_w, 24 * sc, "Generate Building", false, col_green, theme.font_caption)) {
                Vec3 fwd = last_cam_target_ - last_cam_pos_;
                fwd.y = 0.0f;
                fwd = math::length(fwd) > 1e-3f ? math::normalize(fwd) : Vec3{0.0f, 0.0f, -1.0f};
                sgb_generate_building(world, last_cam_pos_ + fwd * 14.0f);
            }
            iy += 30 * sc;
        }

        // Architectural PBR Material Style (512x512 Procedural Concrete / Sandstone / Timber / Steel!)
        ui.text(ix, iy, "Architectural PBR Material", theme.font_caption * sc, col_muted);
        iy += 16 * sc;
        const f32 p4_gap = 4.0f * sc;
        const f32 p4_w = (iw - p4_gap * 3.0f) * 0.25f;
        static constexpr const char* kStyles[4] = {"Concrete", "Sandstone", "Timber", "Steel"};
        for (u8 si = 0; si < 4; ++si) {
            if (btn(ix + (p4_w + p4_gap) * static_cast<f32>(si), iy, p4_w, 22 * sc,
                    kStyles[si], static_cast<u8>(sgb_bp_.cfg.style) == si, col_accent, theme.font_caption)) {
                sgb_bp_.cfg.style = static_cast<renderer::BuildingStyle>(si);
                dirty = true;
            }
        }
        iy += 28 * sc;

        // Layer Visibility Toggles
        ui.text(ix, iy, "Visibility Layers", theme.font_caption * sc, col_muted);
        iy += 16 * sc;
        const f32 c2_w = (iw - 6.0f * sc) * 0.5f;
        if (btn(ix,              iy, c2_w, 22 * sc, sgb_bp_.cfg.show_foundations ? "Foundations: ON" : "Foundations: OFF",
                sgb_bp_.cfg.show_foundations, col_green, theme.font_caption)) { sgb_bp_.cfg.show_foundations = !sgb_bp_.cfg.show_foundations; dirty = true; }
        if (btn(ix + c2_w + 6*sc,iy, c2_w, 22 * sc, sgb_bp_.cfg.show_walls ? "Walls: ON" : "Walls: OFF",
                sgb_bp_.cfg.show_walls, col_green, theme.font_caption)) { sgb_bp_.cfg.show_walls = !sgb_bp_.cfg.show_walls; dirty = true; }
        iy += 26 * sc;
        if (btn(ix,              iy, c2_w, 22 * sc, sgb_bp_.cfg.show_openings ? "Openings: ON" : "Openings: OFF",
                sgb_bp_.cfg.show_openings, col_accent, theme.font_caption)) { sgb_bp_.cfg.show_openings = !sgb_bp_.cfg.show_openings; dirty = true; }
        if (btn(ix + c2_w + 6*sc,iy, c2_w, 22 * sc, sgb_bp_.cfg.show_roof ? "Roof: ON" : "Roof: OFF",
                sgb_bp_.cfg.show_roof, col_amber, theme.font_caption)) { sgb_bp_.cfg.show_roof = !sgb_bp_.cfg.show_roof; dirty = true; }
        iy += 26 * sc;
        if (btn(ix,              iy, iw,   22 * sc, sgb_bp_.cfg.show_props ? "Props & Sconce Lights: ON" : "Props & Sconce Lights: OFF",
                sgb_bp_.cfg.show_props, col_amber, theme.font_caption)) { sgb_bp_.cfg.show_props = !sgb_bp_.cfg.show_props; dirty = true; }
        iy += 28 * sc;

        if (btn(ix,              iy, c2_w, 26 * sc, "Finish & New", false, col_accent, theme.font_label)) {
            sgb_finalize_and_new(true);
        }
        if (btn(ix + c2_w + 6*sc,iy, c2_w, 26 * sc, "Close & Build", false, col_green, theme.font_label)) {
            if (sgb_bp_.nodes.size() >= 3u) {
                sgb_push_undo();
                sgb_bp_.closed = true;
                sgb_mode_ = SgbSubMode::InsertWindow;
                dirty = true;
            }
        }
        iy += 30 * sc;
        if (btn(ix,              iy, c2_w, 24 * sc, "Undo Step", !sgb_undo_stack_.empty(), col_amber, theme.font_caption)) {
            (void)sgb_undo(world);
        }
        if (btn(ix + c2_w + 6*sc,iy, c2_w, 24 * sc, "Clear Openings", false, col_muted, theme.font_caption)) {
            sgb_push_undo();
            sgb_bp_.openings.clear();
            sgb_bp_.props.clear();
            dirty = true;
        }
        iy += 28 * sc;

        if (dirty) sgb_rebuild_building(world);
        (void)col_card;
    }
