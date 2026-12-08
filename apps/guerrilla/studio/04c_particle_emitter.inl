    // ---- NOVA RIGID BODY EMITTER PRO (Zero-Outliner-Bloat C++ / Jolt Instanced Pool!) ----
    void ensure_rigid_emitter_meshes(renderer::WorldRenderer& world) {
        if (emit_meshes_ready_) return;
        emit_meshes_ready_ = true;
        auto upload_poly = [&](const renderer::PolyMesh& pm) -> renderer::MeshId {
            renderer::MeshData md = pm.to_mesh_data();
            return world.upload(md);
        };
        m_emit_cube_   = upload_poly(renderer::PolyMesh::make_box(1.0f, 1.0f, 1.0f));
        m_emit_sphere_ = upload_poly(renderer::PolyMesh::make_sphere(24, 14, 0.5f));
        m_emit_cyl_    = upload_poly(renderer::PolyMesh::make_cylinder(24, 0.5f, 1.0f));
        m_emit_cone_   = upload_poly(renderer::PolyMesh::make_cone(24, 0.5f, 1.0f));
        m_emit_torus_  = upload_poly(renderer::PolyMesh::make_torus(24, 14, 0.42f, 0.14f));
    }

    void ensure_rigid_emitter_palettes(renderer::WorldRenderer& world) {
        if (emit_palettes_ready_) return;
        emit_palettes_ready_ = true;
        // 4 curated Cinema-4D-grade PBR color palettes x 5 distinct materials (still Mega-Batched into <= 5 draws!)
        static constexpr Vec3 kCols[4][5] = {
            // 0: Studio Pastels (Satin MoGraph)
            {{0.96f, 0.42f, 0.48f}, {0.32f, 0.86f, 0.72f}, {0.36f, 0.68f, 0.98f}, {0.98f, 0.82f, 0.34f}, {0.74f, 0.52f, 0.96f}},
            // 1: Jewel Gems (Mirror Clearcoat)
            {{0.86f, 0.08f, 0.24f}, {0.09f, 0.26f, 0.88f}, {0.06f, 0.68f, 0.36f}, {0.96f, 0.58f, 0.06f}, {0.58f, 0.12f, 0.82f}},
            // 2: Precious Metals (Gold / Silver / Rose Gold / Copper / Gunmetal)
            {{0.98f, 0.78f, 0.28f}, {0.92f, 0.94f, 0.97f}, {0.94f, 0.64f, 0.56f}, {0.88f, 0.46f, 0.28f}, {0.24f, 0.26f, 0.30f}},
            // 3: Industrial (Concrete / Terracotta / Iron / Brass / Slate)
            {{0.62f, 0.61f, 0.58f}, {0.68f, 0.34f, 0.22f}, {0.26f, 0.28f, 0.32f}, {0.72f, 0.58f, 0.26f}, {0.34f, 0.40f, 0.46f}},
        };
        for (int p = 0; p < 4; ++p) {
            for (int c = 0; c < 5; ++c) {
                renderer::PbrMaterial pm{};
                pm.base_color_factor = {kCols[p][c].x, kCols[p][c].y, kCols[p][c].z, 1.0f};
                if (p == 0) { pm.metallic = 0.0f; pm.roughness = 0.28f; pm.clearcoat_factor = 0.25f; }
                else if (p == 1) { pm.metallic = 0.05f; pm.roughness = 0.06f; pm.clearcoat_factor = 0.95f; pm.clearcoat_roughness = 0.04f; }
                else if (p == 2) { pm.metallic = 1.0f; pm.roughness = 0.14f; }
                else { pm.metallic = (c == 2 || c == 3) ? 0.80f : 0.05f; pm.roughness = 0.56f; }
                emit_palette_mats_[static_cast<usize>(p)][static_cast<usize>(c)] = world.add_material(pm);
            }
        }
    }


    renderer::MeshId resolve_emitter_variant_mesh(const CraftEntity& e, u8 vidx) const noexcept {
        if (!e.emitter->multi_mesh_mode) {
            return (e.emitter->emit_mesh.id != 0u) ? e.emitter->emit_mesh : m_emit_cube_;
        }
        switch (vidx) {
            case 0u: return m_emit_cube_;
            case 1u: return m_emit_sphere_;
            case 2u: return m_emit_cyl_;
            case 3u: return m_emit_cone_;
            case 4u: return m_emit_torus_;
            case 5u:
                if (e.emitter->custom_slot_mesh.id != 0u) return e.emitter->custom_slot_mesh;
                return (m_crate_.id != 0u) ? m_crate_ : m_emit_cube_;
            default: return m_emit_cube_;
        }
    }

    void sync_emitter_variant_specs(CraftEntity& e) const noexcept {
        auto& cfg = e.emitter->cfg;
        cfg.multi_variant_enabled = e.emitter->multi_mesh_mode;
        static constexpr physics::ShapeType kVShapes[6] = {
            physics::ShapeType::Box, physics::ShapeType::Sphere, physics::ShapeType::Capsule,
            physics::ShapeType::Capsule, physics::ShapeType::Box, physics::ShapeType::Box,
        };
        const Vec3 vhe[6] = {
            {0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f},
            {0.5f, 0.5f, 0.5f}, {0.56f, 0.16f, 0.56f}, e.emitter->custom_slot_half_extents,
        };
        for (usize i = 0; i < 6; ++i) {
            cfg.variants[i].collider_shape = kVShapes[i];
            cfg.variants[i].base_half_extents = vhe[i];
            cfg.variants[i].weight = static_cast<f32>(e.emitter->multi_weights[i]);
        }
    }

    // Bind ANY imported .glb or scene Mesh into Slot 6 of the Multi-Mesh Weighted Pool!
    bool bind_custom_mesh_slot_to_emitter(int emitter_idx) {
        if (emitter_idx < 0 || emitter_idx >= static_cast<int>(entities.size())) return false;
        auto& dst = entities[static_cast<usize>(emitter_idx)];
        if (dst.kind != EntityKind::RigidEmitter) return false;
        int best_i = -1;
        f32 best_d = 1e9f;
        for (usize i = 0; i < entities.size(); ++i) {
            if (static_cast<int>(i) == emitter_idx) continue;
            const auto& o = entities[i];
            if (!o.visible || o.mesh.id == 0u) continue;
            if (o.kind != EntityKind::Mesh && o.kind != EntityKind::GridBox) continue;
            const f32 d = math::length(o.position - dst.position);
            if (d < best_d) { best_d = d; best_i = static_cast<int>(i); }
        }
        if (best_i < 0) {
            toast("Place any Mesh or GLB in the scene first to bind into Multi-Mesh Slot 6!");
            return false;
        }
        const auto& src = entities[static_cast<usize>(best_i)];
        dst.emitter->custom_slot_mesh = src.mesh;
        dst.emitter->custom_slot_half_extents = {
            std::max(0.05f, src.half_extents.x),
            std::max(0.05f, src.half_extents.y),
            std::max(0.05f, src.half_extents.z),
        };
        dst.emitter->custom_slot_label = src.name.size() > 10 ? src.name.substr(0, 10) : src.name;
        dst.emitter->multi_mesh_mode = true;
        if (dst.emitter->multi_weights[5] == 0u) dst.emitter->multi_weights[5] = 10u;
        sync_emitter_variant_specs(dst);
        toast("Multi-Mesh Slot 6 bound -> " + src.name);
        return true;
    }

    bool save_emitter_cache_dialog(int emitter_idx) {
        if (emitter_idx < 0 || emitter_idx >= static_cast<int>(entities.size())) return false;
        auto& e = entities[static_cast<usize>(emitter_idx)];
        auto* em = find_rigid_emitter(e.guid);
        if (!em || em->cached_frame_count() == 0u) {
            toast("Record frames with 'Rec Cache' first before saving .novasim!");
            return false;
        }
        const auto chosen = save_sim_cache_file_dialog();
        on_os_dialog_closed();
        if (chosen.empty()) return false;
        std::string err;
        if (!em->save_cache_file(chosen, &err)) {
            toast("Cache save failed: " + err);
            return false;
        }
        e.emitter->cache_file_path = path_utf8(chosen);
        scene_dirty = true;
        toast(std::format("Saved {} ({} frames, {:.2f} MB)",
                          filename_utf8(chosen), em->cached_frame_count(),
                          static_cast<f32>(em->cache_memory_bytes()) / (1024.0f * 1024.0f)));
        return true;
    }

    bool load_emitter_cache_dialog(int emitter_idx) {
        if (emitter_idx < 0 || emitter_idx >= static_cast<int>(entities.size())) return false;
        auto& e = entities[static_cast<usize>(emitter_idx)];
        const auto chosen = open_sim_cache_file_dialog();
        on_os_dialog_closed();
        if (chosen.empty()) return false;
        auto& em = get_or_create_rigid_emitter(e);
        std::string err;
        if (!em.load_cache_file(chosen, &err)) {
            toast("Cache load failed: " + err);
            return false;
        }
        e.emitter->cache_file_path = path_utf8(chosen);
        e.emitter->cfg.active = false;
        e.emitter->cache_autoplay = true;
        physics_sim_in_editor_ = true;
        scene_dirty = true;
        toast(std::format("Loaded {} ({} frames) — Playback READY!", filename_utf8(chosen), em.cached_frame_count()));
        return true;
    }

    // Bind an EXACT scene Mesh/GLB as a Mesh Surface Emitter (used by Eyedropper Picker & Nearest fallback!)
    bool bind_entity_as_emitter_surface(int emitter_idx, int src_idx, renderer::WorldRenderer& world) {
        if (emitter_idx < 0 || emitter_idx >= static_cast<int>(entities.size())) return false;
        if (src_idx < 0 || src_idx >= static_cast<int>(entities.size()) || src_idx == emitter_idx) return false;
        auto& dst = entities[static_cast<usize>(emitter_idx)];
        if (dst.kind != EntityKind::RigidEmitter) return false;
        const auto& src = entities[static_cast<usize>(src_idx)];
        const Mat4 src_M = src.model_matrix();
        const Mat4 src_R = src.rotation_matrix();
        const Mat4 dst_R = dst.rotation_matrix(); // orthonormal -> transpose = inverse
        auto to_emitter_local_pos = [&](const Vec3& wp) -> Vec3 {
            const Vec3 d = wp - dst.position;
            return {
                d.x * dst_R.m[0][0] + d.y * dst_R.m[0][1] + d.z * dst_R.m[0][2],
                d.x * dst_R.m[1][0] + d.y * dst_R.m[1][1] + d.z * dst_R.m[1][2],
                d.x * dst_R.m[2][0] + d.y * dst_R.m[2][1] + d.z * dst_R.m[2][2],
            };
        };
        auto to_emitter_local_dir = [&](const Vec3& wd) -> Vec3 {
            return math::normalize(Vec3{
                wd.x * dst_R.m[0][0] + wd.y * dst_R.m[0][1] + wd.z * dst_R.m[0][2],
                wd.x * dst_R.m[1][0] + wd.y * dst_R.m[1][1] + wd.z * dst_R.m[1][2],
                wd.x * dst_R.m[2][0] + wd.y * dst_R.m[2][1] + wd.z * dst_R.m[2][2],
            });
        };

        std::vector<physics::SurfaceSamplePoint> pts;
        const renderer::WorldRenderer::CollisionMeshProxy* cp = src.vgeo.valid()
            ? world.vgeo_collision_proxy(src.vgeo)
            : world.mesh_collision_proxy(src.mesh);
        if (cp && cp->indices.size() >= 3u && !cp->positions.empty()) {
            const usize tri_count = cp->indices.size() / 3u;
            const usize step = std::max<usize>(1u, tri_count / 512u);
            pts.reserve(std::min<usize>(tri_count, 512u));
            for (usize t = 0; t < tri_count && pts.size() < 512u; t += step) {
                const u32 i0 = cp->indices[t * 3u + 0u];
                const u32 i1 = cp->indices[t * 3u + 1u];
                const u32 i2 = cp->indices[t * 3u + 2u];
                if (i0 >= cp->positions.size() || i1 >= cp->positions.size() || i2 >= cp->positions.size()) continue;
                const Vec3 p0 = cp->positions[i0];
                const Vec3 p1 = cp->positions[i1];
                const Vec3 p2 = cp->positions[i2];
                const Vec3 lc = (p0 + p1 + p2) * (1.0f / 3.0f);
                const Vec3 ln = math::cross(p1 - p0, p2 - p0);
                if (math::length(ln) < 1e-6f) continue;
                const Vec4 wp4 = src_M * Vec4{lc.x, lc.y, lc.z, 1.0f};
                const Vec4 wn4 = src_R * Vec4{ln.x, ln.y, ln.z, 0.0f};
                pts.push_back({to_emitter_local_pos({wp4.x, wp4.y, wp4.z}),
                               to_emitter_local_dir({wn4.x, wn4.y, wn4.z})});
            }
        }
        // Fallback: uniform 6-face OBB surface grid when mesh has no CPU proxy
        if (pts.empty()) {
            const Vec3 he{
                std::max(0.1f, src.half_extents.x * std::abs(src.scale.x)),
                std::max(0.1f, src.half_extents.y * std::abs(src.scale.y)),
                std::max(0.1f, src.half_extents.z * std::abs(src.scale.z)),
            };
            const Vec3 rgt = src.right_dir(), upv = src.up_dir(), fwd = src.forward_dir();
            for (int u = -2; u <= 2; ++u) {
                for (int v = -2; v <= 2; ++v) {
                    const f32 fu = static_cast<f32>(u) * 0.42f;
                    const f32 fv = static_cast<f32>(v) * 0.42f;
                    pts.push_back({to_emitter_local_pos(src.world_center() + rgt * (fu * he.x) + upv * he.y + fwd * (fv * he.z)),
                                   to_emitter_local_dir(upv)});
                }
            }
        }
        auto& em = get_or_create_rigid_emitter(dst);
        em.set_surface_points(pts);
        dst.emitter->cfg.shape = physics::EmitterShape::MeshSurface;
        dst.emitter->surface_source_label = src.name;
        toast(std::format("Bound Surface Emitter -> {} ({} points)", src.name, pts.size()));
        return true;
    }

    bool bind_nearest_mesh_as_emitter_surface(int emitter_idx, renderer::WorldRenderer& world) {
        if (emitter_idx < 0 || emitter_idx >= static_cast<int>(entities.size())) return false;
        const auto& dst = entities[static_cast<usize>(emitter_idx)];
        int best_i = -1;
        f32 best_d = 1e9f;
        for (usize i = 0; i < entities.size(); ++i) {
            if (static_cast<int>(i) == emitter_idx) continue;
            const auto& o = entities[i];
            if (!o.visible || (o.mesh.id == 0u && !o.vgeo.valid())) continue;
            if (o.kind != EntityKind::Mesh && o.kind != EntityKind::GridBox && o.kind != EntityKind::Plane) continue;
            const f32 d = math::length(o.position - dst.position);
            if (d < best_d) { best_d = d; best_i = static_cast<int>(i); }
        }
        if (best_i < 0) {
            toast("Place a Mesh, Sphere, or GLB near the Emitter first to bind its surface!");
            return false;
        }
        return bind_entity_as_emitter_surface(emitter_idx, best_i, world);
    }

    renderer::MeshId resolve_emitter_mesh(CraftEntity& e, renderer::WorldRenderer& world) {
        ensure_rigid_emitter_meshes(world);
        switch (e.emitter->mesh_preset) {
            case 0u:
                e.emitter->cfg.collider_shape = physics::ShapeType::Box;
                e.emitter->cfg.base_half_extents = {0.5f, 0.5f, 0.5f};
                e.emitter->source_label = "Cube";
                e.emitter->emit_mesh = m_emit_cube_;
                return m_emit_cube_;
            case 1u:
                e.emitter->cfg.collider_shape = physics::ShapeType::Sphere;
                e.emitter->cfg.base_half_extents = {0.5f, 0.5f, 0.5f};
                e.emitter->source_label = "Sphere";
                e.emitter->emit_mesh = m_emit_sphere_;
                return m_emit_sphere_;
            case 2u:
                e.emitter->cfg.collider_shape = physics::ShapeType::Capsule;
                e.emitter->cfg.base_half_extents = {0.5f, 0.5f, 0.5f};
                e.emitter->source_label = "Cylinder";
                e.emitter->emit_mesh = m_emit_cyl_;
                return m_emit_cyl_;
            case 3u:
                e.emitter->cfg.collider_shape = physics::ShapeType::Capsule;
                e.emitter->cfg.base_half_extents = {0.5f, 0.5f, 0.5f};
                e.emitter->source_label = "Cone";
                e.emitter->emit_mesh = m_emit_cone_;
                return m_emit_cone_;
            case 4u:
                e.emitter->cfg.collider_shape = physics::ShapeType::Box;
                e.emitter->cfg.base_half_extents = {0.56f, 0.16f, 0.56f};
                e.emitter->source_label = "Torus";
                e.emitter->emit_mesh = m_emit_torus_;
                return m_emit_torus_;
            case 5u:
                e.emitter->cfg.collider_shape = physics::ShapeType::Box;
                e.emitter->cfg.base_half_extents = {0.5f, 0.5f, 0.5f};
                e.emitter->source_label = "Crate";
                e.emitter->emit_mesh = (m_crate_.id != 0u) ? m_crate_ : m_emit_cube_;
                return e.emitter->emit_mesh;
            case 6u:
            default:
                if (e.emitter->emit_mesh.id != 0u) return e.emitter->emit_mesh;
                e.emitter->mesh_preset = 0u;
                e.emitter->emit_mesh = m_emit_cube_;
                return m_emit_cube_;
        }
    }

    physics::RigidBodyEmitter* find_rigid_emitter(u64 guid) const noexcept {
        const auto it = rigid_emitters_.find(guid);
        return (it != rigid_emitters_.end()) ? it->second.get() : nullptr;
    }

    physics::RigidBodyEmitter& get_or_create_rigid_emitter(const CraftEntity& e) {
        auto& slot = rigid_emitters_[e.guid];
        if (!slot) {
            slot = std::make_unique<physics::RigidBodyEmitter>(e.emitter->cfg);
        }
        return *slot;
    }

    void prune_rigid_emitters() {
        if (rigid_emitters_.empty()) return;
        std::unordered_set<u64> alive_guids;
        alive_guids.reserve(entities.size());
        for (const auto& e : entities) {
            if (e.kind == EntityKind::RigidEmitter) alive_guids.insert(e.guid);
        }
        for (auto it = rigid_emitters_.begin(); it != rigid_emitters_.end();) {
            if (!alive_guids.contains(it->first)) {
                if (it->second) it->second->reset(rigid_world_);
                it = rigid_emitters_.erase(it);
            } else {
                ++it;
            }
        }
    }


    void reattach_rigid_emitters() {
        prune_rigid_emitters();
        for (const auto& e : entities) {
            if (e.kind != EntityKind::RigidEmitter) continue;
            if (auto* em = find_rigid_emitter(e.guid)) {
                em->reattach_to_world(rigid_world_);
            }
        }
    }


    int spawn_rigid_emitter(renderer::WorldRenderer& world, Vec3 pos) {
        ensure_rigid_emitter_meshes(world);
        push_undo("Spawn Rigid Body Emitter");
        CraftEntity e;
        e.name = std::format("Rigid_Emitter_{:02d}", entities.size() + 1);
        e.kind = EntityKind::RigidEmitter;
        e.mesh = m_emit_cube_;
        e.position = {pos.x, pos.y + 3.2f, pos.z};
        e.scale = {1.0f, 1.0f, 1.0f};
        e.local_center = {0.0f, 0.0f, 0.0f};
        e.half_extents = {0.65f, 0.20f, 0.65f};
        e.casts_shadow = false;
        e.has_collider = false;
        e.emitter->mesh_preset = 0u;
        e.emitter->emit_mesh = m_emit_cube_;
        e.emitter->source_label = "Cube";
        e.emitter->cfg.active = true;
        e.emitter->cfg.rate = 24.0f;
        e.emitter->cfg.max_active = 600u;
        e.emitter->cfg.scale_min = 0.24f;
        e.emitter->cfg.scale_max = 0.36f;
        entities.push_back(std::move(e));
        const int idx = static_cast<int>(entities.size()) - 1;
        select_single(idx);
        physics_sim_in_editor_ = true; // Go live immediately in the viewport!
        physics_world_dirty_ = true;
        scene_dirty = true;
        toast("Spawned Rigid Body Emitter Pro (Move/Rotate/Scale live, Drag Materials onto it!)");
        return idx;
    }

    // Kinetic Particle Emitter + Rigid Body Dynamics (Follow Position/Rotation, Pyramid/Cone, End Scale, Zero-G!)
    int spawn_particle_emitter_pro(renderer::WorldRenderer& world, Vec3 pos) {
        ensure_rigid_emitter_meshes(world);
        ensure_rigid_emitter_palettes(world);
        push_undo("Spawn Kinetic Particle Emitter");
        CraftEntity e;
        e.name = std::format("Particle_Emitter_{:02d}", entities.size() + 1);
        e.kind = EntityKind::RigidEmitter;
        e.mesh = m_emit_sphere_;
        e.position = {pos.x, pos.y + 2.2f, pos.z};
        e.scale = {1.0f, 1.0f, 1.0f};
        e.local_center = {0.0f, 0.0f, 0.0f};
        e.half_extents = {0.20f, 0.20f, 0.20f};
        e.casts_shadow = false;
        e.has_collider = false;
        e.emitter->pro_studio_mode = true;
        e.emitter->pro_tab = 0u; // Particle tab open
        e.emitter->mesh_preset = 1u; // Sphere
        e.emitter->emit_mesh = m_emit_sphere_;
        e.emitter->source_label = "Sphere";
        e.emitter->color_variation = true;
        e.emitter->color_palette = 1u; // Jewels
        auto& c = e.emitter->cfg;
        c.active = true;
        c.shape = physics::EmitterShape::Pyramid;
        c.shape_extents = {0.10f, 0.10f, 0.10f}; // 20cm x 20cm Pyramid Emitter
        c.collider_shape = physics::ShapeType::Sphere;
        c.rate = 25.0f;                 // Birthrate: 25
        c.visibility = 1.0f;            // Visibility: 100%
        c.start_frame = 0u;             // Start Emission: 0 F
        c.stop_frame = 300u;            // Stop Emission: 300 F
        c.seed = 0u;                    // Seed: 0
        c.relative_speed = false;
        c.tangential = false;
        c.lifetime = 20.0f;             // Lifetime: 600 F (at 30 FPS)
        c.lifetime_variation = 0.0f;
        c.initial_speed = 1.50f;        // Speed: 150 cm/s
        c.speed_variation = 0.0f;
        c.angular_speed = 6.283185f;    // Rotation: 360 deg/s
        c.rotation_variation = 1.0f;    // Rotation Variation: 100%
        c.scale_min = 0.18f;
        c.scale_max = 0.28f;
        c.end_scale = 1.0f;             // End Scale: 1.0
        c.end_scale_variation = 0.30f;  // End Scale Variation: 30%
        c.angle_horizontal_deg = 0.0f;
        c.angle_vertical_deg = 0.0f;
        c.follow_position = 0.40f;      // Rigid Body -> Forces -> Follow Position: 0.4
        c.follow_rotation = 0.0f;       // Rigid Body -> Forces -> Follow Rotation: 0.0
        c.follow_damping = 1.4f;
        c.gravity_scale = 0.0f;         // Simulation -> Scene -> Gravity: 0 cm (Zero-G!)
        c.time_scale = 1.0f;            // Simulation -> Scene -> Time Scale: 1.0
        c.scene_scale = 1.0f;           // Simulation -> Scene -> Scene Scale: 100 cm
        c.high_density_solver = true;
        c.overlap_free_spawn = true;
        c.max_active = 600u;
        entities.push_back(std::move(e));
        const int idx = static_cast<int>(entities.size()) - 1;
        select_single(idx);
        physics_sim_in_editor_ = true;
        physics_world_dirty_ = true;
        scene_dirty = true;
        toast("Spawned Kinetic Particle Emitter (Zero-G Cluster, Follow Forces, 5 Pro Tabs)!");
        return idx;
    }

    void burst_rigid_emitter(int idx, renderer::WorldRenderer& world) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        auto& e = entities[static_cast<usize>(idx)];
        if (e.kind != EntityKind::RigidEmitter) return;
        (void)resolve_emitter_mesh(e, world);
        if (physics_world_dirty_ || (rigid_world_.bodies().empty() && !entities.empty())) {
            rebuild_rigid_body_world();
        }
        auto& em = get_or_create_rigid_emitter(e);
        auto cfg_scaled = e.emitter->cfg;
        cfg_scaled.shape_extents = {
            cfg_scaled.shape_extents.x * std::abs(e.scale.x),
            cfg_scaled.shape_extents.y * std::abs(e.scale.y),
            cfg_scaled.shape_extents.z * std::abs(e.scale.z),
        };
        em.config() = cfg_scaled;
        const u32 n = em.burst(rigid_world_, e.position, e.orientation(), e.emitter->cfg.burst_count);
        physics_sim_in_editor_ = true;
        toast(std::format("Burst +{} rigid bodies ({} active)", n, em.stats().active_count));
    }

    void reset_rigid_emitter(int idx) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        const auto& e = entities[static_cast<usize>(idx)];
        if (e.kind != EntityKind::RigidEmitter) return;
        if (auto* em = find_rigid_emitter(e.guid)) {
            em->reset(rigid_world_);
            toast("Cleared Rigid Body Emitter pool");
        }
    }

    // Freeze / Bake all live (or scrubbed Timeline Cache!) emitted bodies into real selectable static scene meshes!
    void freeze_rigid_emitter_to_scene(int idx, renderer::WorldRenderer& world) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        auto& src = entities[static_cast<usize>(idx)];
        if (src.kind != EntityKind::RigidEmitter) return;
        ensure_rigid_emitter_meshes(world);
        if (src.emitter->color_variation) ensure_rigid_emitter_palettes(world);
        auto* em = find_rigid_emitter(src.guid);
        if (!em) {
            toast("No active emitted bodies to freeze!");
            return;
        }
        const auto* cached_fr = em->is_playback() ? em->current_playback_frame() : nullptr;
        const usize src_count = cached_fr ? cached_fr->bodies.size() : em->instances().size();
        if (src_count == 0u) {
            toast("No active emitted bodies to freeze!");
            return;
        }
        (void)resolve_emitter_mesh(src, world);
        const renderer::MaterialId fallback_mat = src.emitter->emit_material.valid() ? src.emitter->emit_material : src.material;
        const std::string mat_path = !src.emitter->emit_material_path.empty() ? src.emitter->emit_material_path : src.material_path;
        const std::string base_nm = src.emitter->multi_mesh_mode ? "MultiMesh" : (src.emitter->source_label.empty() ? "Baked_Body" : src.emitter->source_label);
        const bool casts_sh = src.emitter->casts_shadow;
        const bool col_var = src.emitter->color_variation;
        const u8 pal_idx = std::min<u8>(src.emitter->color_palette, 3u);
        const bool multi_m = src.emitter->multi_mesh_mode;
        const Vec3 base_he = src.emitter->cfg.base_half_extents;
        const physics::ShapeType col_sh = src.emitter->cfg.collider_shape;

        struct BakeRec { Vec3 pos; math::Quat rot; Vec3 sc; u32 hash; u8 vidx; };
        std::vector<BakeRec> snap;
        const usize cap_bake = std::min<usize>(src_count, 512u);
        snap.reserve(cap_bake);
        if (cached_fr) {
            for (usize k = 0; k < cap_bake; ++k) {
                const auto& c = cached_fr->bodies[k];
                snap.push_back({c.position, c.rotation, c.scale, c.seed_hash, c.variant_index});
            }
        } else {
            for (usize k = 0; k < cap_bake; ++k) {
                const auto& inst = em->instances()[k];
                snap.push_back({inst.position, inst.rotation, inst.scale * inst.fade_scale, inst.seed_hash, inst.variant_index});
            }
        }
        const CraftEntity src_copy = src;

        push_undo("Freeze Emitter Pile to Scene");
        const u32 gid = next_group_id_++;
        for (usize k = 0; k < snap.size(); ++k) {
            const auto& r = snap[k];
            CraftEntity b;
            b.name = std::format("{}_Baked_{:03d}", base_nm, k + 1);
            b.kind = EntityKind::Mesh;
            b.mesh = resolve_emitter_variant_mesh(src_copy, r.vidx);
            b.material = col_var ? emit_palette_mats_[pal_idx][r.hash % 5u] : fallback_mat;
            b.material_path = col_var ? std::string{} : mat_path;
            b.position = r.pos;
            b.set_orientation(r.rot);
            b.scale = r.sc;
            b.half_extents = multi_m ? Vec3{0.5f, 0.5f, 0.5f} : base_he;
            b.casts_shadow = casts_sh;
            b.has_collider = true;
            b.phys.shape = (multi_m && r.vidx == 1u) ? physics::ShapeType::Sphere : col_sh;
            b.phys.body_type = physics::BodyType::Static;
            b.group_id = gid;
            entities.push_back(std::move(b));
        }
        entities[static_cast<usize>(idx)].emitter->cfg.active = false;
        entities[static_cast<usize>(idx)].emitter->cache_autoplay = false;
        em->set_playback(false);
        em->reset(rigid_world_);
        physics_world_dirty_ = true;
        scene_dirty = true;
        world.invalidate_shadows();
        world.invalidate_contact_ao();
        toast(std::format("Frozen {} bodies into grouped Static Scene Meshes!", snap.size()));
    }

    // Copy any Mesh entity from the scene as this Emitter's source asset!
    bool copy_scene_mesh_to_emitter(int emitter_idx, int source_idx) {
        if (emitter_idx < 0 || emitter_idx >= static_cast<int>(entities.size())) return false;
        if (source_idx < 0 || source_idx >= static_cast<int>(entities.size()) || source_idx == emitter_idx) return false;
        const auto& src = entities[static_cast<usize>(source_idx)];
        if (src.mesh.id == 0u) return false;
        auto& dst = entities[static_cast<usize>(emitter_idx)];
        dst.emitter->mesh_preset = 6u;
        dst.emitter->emit_mesh = src.mesh;
        dst.emitter->emit_material = src.material;
        dst.emitter->emit_material_path = src.material_path;
        dst.emitter->source_label = src.name;
        dst.emitter->cfg.base_half_extents = {
            std::max(0.05f, src.half_extents.x),
            std::max(0.05f, src.half_extents.y),
            std::max(0.05f, src.half_extents.z),
        };
        dst.emitter->cfg.collider_shape = src.phys.shape;
        toast("Emitter source mesh set -> " + src.name);
        return true;
    }

    // Zero-Bloat Mega-Batch Draw Submission: pushes all live (or scrubbed cache!) emitted bodies directly to WorldRenderer!
    void push_rigid_emitter_draws(std::vector<renderer::WorldDrawItem>& items) {
        for (const auto& e : entities) {
            if (!e.visible || e.kind != EntityKind::RigidEmitter) continue;
            const auto* em = find_rigid_emitter(e.guid);
            if (!em) continue;
            const renderer::MaterialId base_mat = e.emitter->emit_material.valid() ? e.emitter->emit_material : e.material;
            const bool casts_sh = e.emitter->casts_shadow;
            const bool use_pal = e.emitter->color_variation && emit_palettes_ready_;
            const u8 pal_idx = std::min<u8>(e.emitter->color_palette, 3u);
            const u32 vis_pct = static_cast<u32>(std::clamp(std::lround(e.emitter->cfg.visibility * 100.0f), 0L, 100L));
            if (vis_pct == 0u) continue;

            auto push_one = [&](const Vec3& pos, const math::Quat& rot, const Vec3& s, u32 hash, u8 vidx) {
                if (vis_pct < 100u && (hash % 100u) >= vis_pct) return;
                const renderer::MeshId mid = resolve_emitter_variant_mesh(e, vidx);
                if (mid.id == 0u) return;
                const physics::Mat3 R = physics::quat_to_mat3(rot);
                Mat4 M = Mat4::identity();
                M.m[0] = {R.c[0].x * s.x, R.c[0].y * s.x, R.c[0].z * s.x, 0.0f};
                M.m[1] = {R.c[1].x * s.y, R.c[1].y * s.y, R.c[1].z * s.y, 0.0f};
                M.m[2] = {R.c[2].x * s.z, R.c[2].y * s.z, R.c[2].z * s.z, 0.0f};
                M.m[3] = {pos.x, pos.y, pos.z, 1.0f};
                renderer::WorldDrawItem di{mid, M};
                di.material = use_pal ? emit_palette_mats_[pal_idx][hash % 5u] : base_mat;
                di.casts_shadow = casts_sh;
                di.world_lock_uv = false;
                items.push_back(std::move(di));
            };

            if (const auto* cf = em->current_playback_frame()) {
                for (const auto& b : cf->bodies) {
                    push_one(b.position, b.rotation, b.scale, b.seed_hash, b.variant_index);
                }
            } else {
                for (const auto& inst : em->instances()) {
                    push_one(inst.position, inst.rotation, inst.scale * inst.fade_scale, inst.seed_hash, inst.variant_index);
                }
            }
        }
    }


