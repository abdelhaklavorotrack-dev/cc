    int spawn_plane(renderer::WorldRenderer& world, Vec3 pos = {0.0f, 0.0f, 0.0f}) {
        push_undo();
        CraftEntity e;
        e.name = std::format("Plane_{:02d}", static_cast<int>(entities.size()) + 1);
        e.kind = EntityKind::Plane;
        e.mesh = m_plane_;
        e.material = mats_.dirt_road;
        e.position = pos;
        e.scale = {1.0f, 1.0f, 1.0f};
        e.local_center = {0, 0.0f, 0};
        e.half_extents = {8.0f, 0.06f, 8.0f};
        e.pom_depth = 0.022f;
        e.casts_shadow = false;
        e.has_collider = true;
        e.phys.body_type = physics::BodyType::Static;
        e.phys.friction = 0.65f;
        e.phys.restitution = 0.08f;
        e.world_lock_uv = true;
        entities.push_back(std::move(e));
        selected = static_cast<int>(entities.size()) - 1;
        inspect_sky = false;
        physics_world_dirty_ = true;
        world.invalidate_contact_ao();
        toast("Added 3D PBR Ground Plane (Solid Collision Surface)");
        return selected;
    }

    // Spawn a dedicated Solid Collision Surface (exact flush 0.5m downward Jolt slab — tilt/scale freely as floor or ramp!)
    int spawn_collision_surface(renderer::WorldRenderer& world, Vec3 pos = {0.0f, 0.0f, 0.0f}) {
        push_undo();
        CraftEntity e;
        e.name = std::format("CollisionSurface_{:02d}", static_cast<int>(entities.size()) + 1);
        e.kind = EntityKind::Plane;
        e.mesh = m_plane_;
        e.material = mats_.stone_wall.id != 0u ? mats_.stone_wall : mats_.dirt_road;
        e.position = pos;
        e.scale = {0.75f, 1.0f, 0.75f}; // 12m x 12m solid surface
        e.local_center = {0.0f, 0.0f, 0.0f};
        e.half_extents = {8.0f, 0.06f, 8.0f};
        e.pom_depth = 0.015f;
        e.casts_shadow = false;
        e.has_collider = true;
        e.phys.body_type = physics::BodyType::Static;
        e.phys.shape = physics::ShapeType::Box;
        e.phys.material = physics::PhysicsMaterialPreset::Concrete;
        e.phys.friction = 0.72f;
        e.phys.restitution = 0.08f;
        e.world_lock_uv = true;
        entities.push_back(std::move(e));
        selected = static_cast<int>(entities.size()) - 1;
        inspect_sky = false;
        inspect_camera = false;
        physics_world_dirty_ = true;
        rigid_world_.wake_all();
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast("Added Collision Surface (Solid Jolt Floor/Ramp — Move/Rotate/Scale freely!)");
        return selected;
    }

    // Spawn an Unreal-style 3D Cine Camera Actor in the scene (movable, rotatable, pilotable!)
    int spawn_cine_camera(renderer::WorldRenderer& world, Vec3 pos, Vec3 rot_deg = {0.0f, 0.0f, 0.0f}) {
        push_undo();
        int cam_num = 1;
        for (const auto& existing : entities) {
            if (existing.kind == EntityKind::CineCamera) ++cam_num;
        }
        CraftEntity e;
        e.name = std::format("CineCamera_{:02d}", cam_num);
        e.kind = EntityKind::CineCamera;
        e.mesh = m_cine_cam_;
        e.material = {};
        e.position = pos;
        e.rotation_deg = rot_deg;
        e.scale = {1.0f, 1.0f, 1.0f};
        e.local_center = {0.0f, 0.0f, 0.0f};
        e.half_extents = {0.32f, 0.24f, 0.42f};
        e.casts_shadow = false;
        e.has_collider = false;
        e.pom_depth = 0.0f;
        e.camera->focal_mm = camera_rig.focal_length_mm;
        e.camera->aperture = camera_rig.lens.aperture_fstop;
        e.camera->focus_dist = camera_rig.lens.focus_distance;
        e.camera->dof_strength = camera_rig.lens.dof_strength;
        e.camera->sensor = camera_rig.sensor;
        entities.push_back(std::move(e));
        selected = static_cast<int>(entities.size()) - 1;
        inspector_tab = InspectorTab::Object;
        right_panel_open = true;
        inspect_sky = false;
        inspect_camera = false;
        world.invalidate_contact_ao();
        toast("Inserted Cine Camera Actor (Move/Rotate with Gizmo or click PILOT CAMERA!)");
        return selected;
    }

    // Spawn an Unreal-style Player Pawn / PlayerStart actor (also available via Drag & Drop in FILES tab!)
    int spawn_player_pawn(renderer::WorldRenderer& world, Vec3 pos, f32 yaw_deg = 0.0f) {
        push_undo();
        for (auto& existing : entities) {
            if (existing.kind == EntityKind::PlayerPawn) existing.pawn->active_spawn = false;
        }
        int pawn_num = 1;
        for (const auto& existing : entities) {
            if (existing.kind == EntityKind::PlayerPawn) ++pawn_num;
        }
        CraftEntity e;
        e.name = std::format("PlayerPawn_{:02d}", pawn_num);
        e.kind = EntityKind::PlayerPawn;
        e.mesh = m_player_pawn_;
        e.material = {};
        e.position = {pos.x, ground_height_at(pos.x, pos.z), pos.z};
        e.rotation_deg = {0.0f, yaw_deg, 0.0f};
        e.scale = {1.0f, 1.0f, 1.0f};
        e.local_center = {0.0f, 0.88f, 0.0f};
        e.half_extents = {0.42f, 0.88f, 0.42f};
        e.casts_shadow = true;
        e.has_collider = false;
        e.pom_depth = 0.0f;
        e.pawn->active_spawn = true;
        entities.push_back(std::move(e));
        selected = static_cast<int>(entities.size()) - 1;
        inspector_tab = InspectorTab::Object;
        right_panel_open = true;
        inspect_sky = false;
        inspect_camera = false;
        world.invalidate_contact_ao();
        toast("Placed Player Pawn! Press > PLAY [F5] to spawn here.");
        return selected;
    }

    [[nodiscard]] int find_active_player_pawn() const noexcept {
        int fallback = -1;
        for (usize i = 0; i < entities.size(); ++i) {
            if (entities[i].kind == EntityKind::PlayerPawn && entities[i].visible) {
                if (entities[i].pawn->active_spawn) return static_cast<int>(i);
                if (fallback < 0) fallback = static_cast<int>(i);
            }
        }
        return fallback;
    }

    void exit_cine_camera_pilot() noexcept {
        if (piloted_camera_entity >= 0) {
            piloted_camera_entity = -1;
            toast("Exited Cine Camera Pilot -> Free Viewport");
        }
    }

    // ---- 3D MESH MODELING ENGINE (Blender-Style MODEL Mode: Loop Cut, Extrude, Inset, Bevel, Subdivide) ----
    int spawn_editable_poly(renderer::WorldRenderer& world, const std::string& base_name,
                            renderer::PolyMesh pm, Vec3 pos, bool world_grid = false) {
        push_undo();
        CraftEntity e;
        e.name = std::format("{}_{:02d}", base_name, static_cast<int>(entities.size()) + 1);
        e.kind = EntityKind::Mesh;
        e.poly_mesh = std::move(pm);
        e.poly_mesh->compute_bounds(e.local_center, e.half_extents);
        if (world_grid) {
            // World grid material baked into the FIRST upload (no immediate replace_mesh right after the upload).
            e.poly_slot_colors.assign(1, Vec4{1.0f, 1.0f, 1.0f, kWorldGridMatId});
            e.mesh = world.upload(e.poly_mesh->to_mesh_data(e.poly_slot_colors[0]));
            e.material = renderer::MaterialId{};
        } else {
            e.mesh = world.upload(e.poly_mesh->to_mesh_data());
            e.material = clay_scene ? renderer::MaterialId{} : mats_.stone_wall;
        }
        e.position = pos;
        e.scale = {1.0f, 1.0f, 1.0f};
        e.pom_depth = 0.018f;
        e.world_lock_uv = true;
        e.has_collider = true;
        entities.push_back(std::move(e));
        selected = static_cast<int>(entities.size()) - 1;
        inspect_sky = false;
        inspect_camera = false;
        physics_world_dirty_ = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        return selected;
    }

    // For continuous UI edits (sliders): at most ~15 GPU mesh rebuilds per second, the last value is
    // flushed by the deferred-sync pass once the throttle window has passed.
    void request_poly_sync(CraftEntity& ent, renderer::WorldRenderer& world) {
        const f64 now = std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (now - last_poly_sync_ < (1.0 / 15.0)) { poly_sync_deferred_ = true; return; }
        last_poly_sync_ = now;
        sync_poly_mesh_to_gpu(ent, world);
    }

    void sync_poly_mesh_to_gpu(CraftEntity& ent, renderer::WorldRenderer& world) {
        if (!ent.poly_mesh.has_value() || ent.poly_mesh->empty()) return;
        // replace_mesh() calls device_.wait_idle() + rebuilds BLAS/LODs. Throttle to ~15 Hz
        // during live modal drags; the wireframe preview still updates every frame.
        const bool modal_drag =
            mesh_edit.op_mode == MeshOpMode::ExtrudeDrag || mesh_edit.op_mode == MeshOpMode::ScaleDrag ||
            mesh_edit.op_mode == MeshOpMode::GrabDrag    || mesh_edit.op_mode == MeshOpMode::RotateDrag ||
            mesh_edit.op_mode == MeshOpMode::InsetDrag   || mesh_edit.op_mode == MeshOpMode::BevelDrag;
        if (modal_drag) {
            const f64 now = std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (now - last_poly_sync_ < (1.0 / 15.0)) { poly_sync_deferred_ = true; return; }
            last_poly_sync_ = now;
        }
        poly_sync_deferred_ = false;
        // Faces created by the last edit op get the texture coordinates of the surface they were cut from
        if (mesh_edit.active && !mesh_edit.undo_stack.empty()) {
            ent.poly_mesh->transfer_uvs_from(mesh_edit.undo_stack.back());
        }
        ent.poly_mesh->compute_bounds(ent.local_center, ent.half_extents);
        auto upload_into = [&](renderer::MeshId& id, const renderer::MeshData& md) {
            if (md.vertices.empty() || md.indices.empty()) { id = {}; return; }
            if (id.id == 0 || !world.replace_mesh(id, md)) id = world.upload(md);
        };
        const u32 nslots = ent.poly_slot_colors.empty() ? 1u
                                                       : std::max(1u, static_cast<u32>(ent.poly_slot_colors.size()));
        if (nslots <= 1u) {
            const Vec4 c0 = ent.poly_slot_colors.empty() ? Vec4{1.0f, 1.0f, 1.0f, 0.0f} : ent.poly_slot_colors[0];
            upload_into(ent.mesh, ent.poly_mesh->to_mesh_data(c0));
        } else {
            ent.poly_slot_meshes.resize(nslots);
            for (u32 k = 0; k < nslots; ++k) {
                const renderer::MeshData md = ent.poly_mesh->to_mesh_data(ent.poly_slot_colors[k], static_cast<i32>(k));
                upload_into(k == 0 ? ent.mesh : ent.poly_slot_meshes[k], md);
            }
            ent.poly_slot_meshes[0] = ent.mesh;
        }
        world.invalidate_shadows();
        world.invalidate_contact_ao();
    }

    // Full-resolution source triangles of a VGEO entity, read back from its .vgeo cache next to the source file.
    // Returns per-triangle VGEO slice indices in `tri_slice` (hidden layers are skipped).
    bool load_vgeo_edit_source(const CraftEntity& ent, renderer::MeshData& out, std::vector<u32>& tri_slice) {
        std::string src = ent.source_path;
        if (src.empty() && ent.group_id != 0u) {
            for (const auto& o : entities) {
                if (o.group_id == ent.group_id && !o.source_path.empty()) { src = o.source_path; break; }
            }
        }
        if (src.empty()) return false;
        std::filesystem::path p(src);
        std::error_code ec;
        if (!std::filesystem::exists(p, ec)) p = resolve_script_path(src);
        const u64 src_size = std::filesystem::file_size(p, ec);
        if (ec) return false;
        const auto ftime = std::filesystem::last_write_time(p, ec);
        if (ec) return false;
        const i64 src_mtime = static_cast<i64>(ftime.time_since_epoch().count());
        std::filesystem::path cache_path = p;
        cache_path += ".vgeo";
        renderer::VGeoCacheInfo ci{};
        if (!renderer::peek_vgeo_cache_info(cache_path, src_size, src_mtime, ci)) return false;
        renderer::VGeoAsset asset;
        if (!renderer::load_vgeo_cache(cache_path, src_size, src_mtime, ci.scale_fingerprint, asset)) return false;
        // Leaf (full detail) triangles only, compacted to the vertices they use
        std::vector<u32> remap(asset.vertices.size(), ~0u);
        out = {};
        tri_slice.clear();
        for (u32 si = 0; si < static_cast<u32>(asset.slices.size()); ++si) {
            if (si < 64u && ((ent.vgeo_slice_mask >> si) & 1ull) == 0ull) continue;
            const auto& sl = asset.slices[si];
            const usize end = static_cast<usize>(sl.rt_index_offset) + sl.rt_index_count;
            if (end > asset.rt_indices.size()) continue;
            for (usize i = sl.rt_index_offset; i + 2 < end; i += 3) {
                for (usize k = 0; k < 3; ++k) {
                    const u32 v = asset.rt_indices[i + k];
                    if (v >= asset.vertices.size()) break;
                    if (remap[v] == ~0u) {
                        remap[v] = static_cast<u32>(out.vertices.size());
                        out.vertices.push_back(asset.vertices[v]);
                    }
                    out.indices.push_back(remap[v]);
                }
                if (out.indices.size() % 3u != 0u) { out.indices.resize(out.indices.size() - out.indices.size() % 3u); continue; }
                tri_slice.push_back(si);
            }
        }
        return out.indices.size() >= 3;
    }

    // Loads the .vgeo disk cache associated with a VGEO entity (shared by Poly Edit, Detach Layer, and Split Bodies).
    bool load_vgeo_disk_asset(const CraftEntity& ent, renderer::VGeoAsset& out_asset) {
        std::string src = ent.source_path;
        if (src.empty() && ent.group_id != 0u) {
            for (const auto& o : entities) {
                if (o.group_id == ent.group_id && !o.source_path.empty()) { src = o.source_path; break; }
            }
        }
        if (src.empty()) return false;
        std::filesystem::path p(src);
        std::error_code ec;
        if (!std::filesystem::exists(p, ec)) p = resolve_script_path(src);
        const u64 src_size = std::filesystem::file_size(p, ec);
        if (ec) return false;
        const auto ftime = std::filesystem::last_write_time(p, ec);
        if (ec) return false;
        const i64 src_mtime = static_cast<i64>(ftime.time_since_epoch().count());
        std::filesystem::path cache_path = p;
        cache_path += ".vgeo";
        renderer::VGeoCacheInfo ci{};
        if (!renderer::peek_vgeo_cache_info(cache_path, src_size, src_mtime, ci)) return false;
        return renderer::load_vgeo_cache(cache_path, src_size, src_mtime, ci.scale_fingerprint, out_asset);
    }

    // Helper: extracts ONE slice from a loaded VGeoAsset into a pivot-centered MeshData + local center & half extents.
    static bool extract_vgeo_slice_mesh(const renderer::VGeoAsset& asset, u32 slice_idx,
                                        renderer::MeshData& out_mesh, Vec3& out_pivot_local, Vec3& out_half_extents) {
        out_mesh = {};
        if (slice_idx >= asset.slices.size()) return false;
        const auto& sl = asset.slices[slice_idx];
        const usize end = static_cast<usize>(sl.rt_index_offset) + sl.rt_index_count;
        if (sl.rt_index_count < 3u || end > asset.rt_indices.size()) return false;
        std::vector<u32> remap(asset.vertices.size(), ~0u);
        Vec3 bmin{1e30f, 1e30f, 1e30f}, bmax{-1e30f, -1e30f, -1e30f};
        out_mesh.indices.reserve(sl.rt_index_count);
        for (usize i = sl.rt_index_offset; i + 2 < end; i += 3) {
            u32 tri[3]{};
            bool ok = true;
            for (usize k = 0; k < 3; ++k) {
                const u32 v = asset.rt_indices[i + k];
                if (v >= asset.vertices.size()) { ok = false; break; }
                if (remap[v] == ~0u) {
                    remap[v] = static_cast<u32>(out_mesh.vertices.size());
                    const auto& vert = asset.vertices[v];
                    out_mesh.vertices.push_back(vert);
                    bmin = {std::min(bmin.x, vert.position.x), std::min(bmin.y, vert.position.y), std::min(bmin.z, vert.position.z)};
                    bmax = {std::max(bmax.x, vert.position.x), std::max(bmax.y, vert.position.y), std::max(bmax.z, vert.position.z)};
                }
                tri[k] = remap[v];
            }
            if (ok) {
                out_mesh.indices.push_back(tri[0]);
                out_mesh.indices.push_back(tri[1]);
                out_mesh.indices.push_back(tri[2]);
            }
        }
        if (out_mesh.vertices.size() < 3u || out_mesh.indices.size() < 3u) return false;
        out_pivot_local = {(bmin.x + bmax.x) * 0.5f, (bmin.y + bmax.y) * 0.5f, (bmin.z + bmax.z) * 0.5f};
        out_half_extents = {std::max((bmax.x - bmin.x) * 0.5f, 0.05f),
                            std::max((bmax.y - bmin.y) * 0.5f, 0.05f),
                            std::max((bmax.z - bmin.z) * 0.5f, 0.05f)};
        // Recenter vertices around their own pivot so the Gizmo sits right on the detached body!
        for (auto& v : out_mesh.vertices) {
            v.position = v.position - out_pivot_local;
        }
        return true;
    }

    // Strips trailing triangle count suffix like "M_Glass_0 (98k)" -> "M_Glass_0"
    static std::string strip_layer_tri_suffix(std::string_view layer_name) {
        const usize lp = layer_name.rfind(" (");
        if (lp != std::string_view::npos && lp > 0u && layer_name.back() == ')') {
            return std::string(layer_name.substr(0u, lp));
        }
        return std::string(layer_name);
    }

    // Detaches a single VGEO material layer into an independent CraftEntity (its own Transform, Physics Body,
    // Material & Script) and disables that slice in the parent VGEO entity (full Ctrl+Z Undo support!).
    int detach_vgeo_slice_to_entity(int ent_idx, u32 slice_idx, renderer::WorldRenderer& world,
                                    bool as_dynamic_body = false) {
        if (ent_idx < 0 || ent_idx >= static_cast<int>(entities.size())) return -1;
        if (!entities[static_cast<usize>(ent_idx)].vgeo.valid() || slice_idx >= 64u) return -1;
        renderer::VGeoAsset asset;
        if (!load_vgeo_disk_asset(entities[static_cast<usize>(ent_idx)], asset)) {
            toast("Cannot detach layer: .vgeo cache not found next to source file");
            return -1;
        }
        renderer::MeshData smesh;
        Vec3 pivot_local{0, 0, 0}, he{0.5f, 0.5f, 0.5f};
        if (!extract_vgeo_slice_mesh(asset, slice_idx, smesh, pivot_local, he)) {
            toast("Layer has no extractable triangles");
            return -1;
        }
        const auto slice_mats = world.vgeo_slice_materials(entities[static_cast<usize>(ent_idx)].vgeo);
        const renderer::MeshId new_mid = world.upload(smesh);
        if (new_mid.id == 0u) {
            toast("Failed to upload detached layer mesh to GPU");
            return -1;
        }

        const std::string raw_lname =
            slice_idx < entities[static_cast<usize>(ent_idx)].vgeo_layer_names.size()
                ? entities[static_cast<usize>(ent_idx)].vgeo_layer_names[slice_idx]
                : ("Layer_" + std::to_string(slice_idx));
        const std::string clean_lname = strip_layer_tri_suffix(raw_lname);
        push_undo("Detach Layer " + clean_lname);

        CraftEntity& parent = entities[static_cast<usize>(ent_idx)];
        const u64 parent_guid = ensure_entity_guid(parent);
        const Mat4 parent_xf = parent.model_matrix();
        const bool is_col_layer = is_collision_layer_name(raw_lname);

        CraftEntity child;
        child.name = parent.name + " / " + clean_lname;
        child.kind = EntityKind::Mesh;
        child.mesh = new_mid;
        if (slice_idx < slice_mats.size() && slice_mats[slice_idx].valid()) {
            child.material = slice_mats[slice_idx];
        } else {
            child.material = parent.material;
        }
        child.position = math::transform_point(parent_xf, pivot_local);
        child.rotation_deg = parent.rotation_deg;
        child.scale = parent.scale;
        child.local_center = {0.0f, 0.0f, 0.0f};
        child.half_extents = he;
        child.uv_tile = parent.uv_tile;
        child.uv_offset = parent.uv_offset;
        child.uv_rotation_deg = parent.uv_rotation_deg;
        child.pom_depth = parent.pom_depth;
        child.world_lock_uv = false;
        child.two_sided = (slice_idx < asset.slices.size() && asset.slices[slice_idx].two_sided != 0u) || parent.two_sided;
        child.casts_shadow = !is_col_layer && parent.casts_shadow;
        child.visible = is_col_layer ? ((parent.vgeo_slice_mask >> slice_idx) & 1ull) != 0ull : true;
        child.parent_guid = parent_guid;
        child.has_collider = true;
        if (as_dynamic_body && !is_col_layer) {
            child.phys.body_type = physics::BodyType::Dynamic;
            child.phys.shape = physics::ShapeType::Box;
            child.use_complex_collision = false;
            const f32 vol = std::max(0.01f, (he.x * 2.0f * std::abs(child.scale.x)) *
                                            (he.y * 2.0f * std::abs(child.scale.y)) *
                                            (he.z * 2.0f * std::abs(child.scale.z)));
            child.phys.mass = std::clamp(vol * 180.0f, 0.5f, 5000.0f);
        } else {
            child.phys.body_type = physics::BodyType::Static;
            child.use_complex_collision = true;
        }
        if (is_col_layer && !child.visible) {
            render_controls.collide_when_hidden = true;
        }
        (void)ensure_entity_guid(child);

        // Disable detached slice in parent VGEO so there is zero double-rendering or double-collision
        parent.vgeo_slice_mask &= ~(1ull << slice_idx);
        parent.vgeo_collision_mask &= ~(1ull << slice_idx);

        entities.push_back(std::move(child));
        const int new_idx = static_cast<int>(entities.size()) - 1;
        select_single(new_idx);
        selected_vgeo_slice_ = -1;
        rigid_world_renderer_ = &world;
        physics_world_dirty_ = true;
        scene_dirty = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast(std::format("Detached '{}' as independent {} body ({} tris)",
                          clean_lname, as_dynamic_body ? "Dynamic" : "Static",
                          smesh.indices.size() / 3u));
        return new_idx;
    }

    // Splits ALL active layers of a single VGEO mesh into independent per-layer CraftEntity bodies
    // parented under the original entity so each part can be transformed, simulated, scripted or fractured separately!
    int split_vgeo_to_separate_bodies(int ent_idx, renderer::WorldRenderer& world) {
        if (ent_idx < 0 || ent_idx >= static_cast<int>(entities.size())) return 0;
        if (!entities[static_cast<usize>(ent_idx)].vgeo.valid()) return 0;
        renderer::VGeoAsset asset;
        if (!load_vgeo_disk_asset(entities[static_cast<usize>(ent_idx)], asset)) {
            toast("Cannot split mesh: .vgeo cache not found next to source file");
            return 0;
        }
        const auto slice_mats = world.vgeo_slice_materials(entities[static_cast<usize>(ent_idx)].vgeo);
        const usize n_sl = std::min<usize>(asset.slices.size(), 64u);
        if (n_sl <= 1u) {
            toast("Mesh only has 1 layer — nothing to split");
            return 0;
        }
        push_undo("Split Mesh into Separate Bodies");
        const u64 parent_guid = ensure_entity_guid(entities[static_cast<usize>(ent_idx)]);
        const CraftEntity parent_copy = entities[static_cast<usize>(ent_idx)];
        const Mat4 parent_xf = parent_copy.model_matrix();
        int spawned = 0;
        for (u32 si = 0; si < static_cast<u32>(n_sl); ++si) {
            const bool vis = ((parent_copy.vgeo_slice_mask >> si) & 1ull) != 0ull;
            const bool col = ((parent_copy.vgeo_collision_mask >> si) & 1ull) != 0ull;
            if (!vis && !col) continue;
            renderer::MeshData smesh;
            Vec3 pivot_local{0, 0, 0}, he{0.5f, 0.5f, 0.5f};
            if (!extract_vgeo_slice_mesh(asset, si, smesh, pivot_local, he)) continue;
            const renderer::MeshId new_mid = world.upload(smesh);
            if (new_mid.id == 0u) continue;
            const std::string raw_lname =
                si < parent_copy.vgeo_layer_names.size()
                    ? parent_copy.vgeo_layer_names[si]
                    : ("Layer_" + std::to_string(si));
            const std::string clean_lname = strip_layer_tri_suffix(raw_lname);
            const bool is_col_layer = is_collision_layer_name(raw_lname);
            CraftEntity child;
            child.name = clean_lname;
            child.kind = EntityKind::Mesh;
            child.mesh = new_mid;
            child.material = (si < slice_mats.size() && slice_mats[si].valid()) ? slice_mats[si] : parent_copy.material;
            child.position = math::transform_point(parent_xf, pivot_local);
            child.rotation_deg = parent_copy.rotation_deg;
            child.scale = parent_copy.scale;
            child.local_center = {0.0f, 0.0f, 0.0f};
            child.half_extents = he;
            child.uv_tile = parent_copy.uv_tile;
            child.uv_offset = parent_copy.uv_offset;
            child.uv_rotation_deg = parent_copy.uv_rotation_deg;
            child.pom_depth = parent_copy.pom_depth;
            child.world_lock_uv = false;
            child.two_sided = (asset.slices[si].two_sided != 0u) || parent_copy.two_sided;
            child.casts_shadow = !is_col_layer && parent_copy.casts_shadow;
            child.visible = vis;
            child.has_collider = col;
            child.use_complex_collision = col;
            child.phys.body_type = physics::BodyType::Static;
            child.parent_guid = parent_guid;
            if (col && !vis) render_controls.collide_when_hidden = true;
            (void)ensure_entity_guid(child);
            entities.push_back(std::move(child));
            ++spawned;
        }
        if (spawned > 0) {
            CraftEntity& parent = entities[static_cast<usize>(ent_idx)];
            parent.vgeo_slice_mask = 0ull;
            parent.vgeo_collision_mask = 0ull;
            parent.has_collider = false;
            parent.expanded = false;
            selected_vgeo_slice_ = -1;
            rigid_world_renderer_ = &world;
            physics_world_dirty_ = true;
            scene_dirty = true;
            world.invalidate_contact_ao();
            world.invalidate_shadows();
            toast(std::format("Split '{}' into {} independent bodies (Ctrl+Z to undo)", parent.name, spawned));
        }
        return spawned;
    }

    // Converts ANY mesh entity into an editable PolyMesh (textured assets keep UVs, materials and vertex colours).
    bool convert_mesh_to_poly(CraftEntity& ent, renderer::WorldRenderer& world) {
        renderer::MeshData src;
        std::vector<u32> tri_src_slot;            // per source triangle: VGEO slice (or 0)
        std::vector<renderer::MaterialId> src_slot_mats;
        if (ent.vgeo.valid()) {
            if (!load_vgeo_edit_source(ent, src, tri_src_slot)) {
                toast("Cannot edit '" + ent.name + "': its .vgeo cache was not found next to the source file - re-import it");
                return false;
            }
            src_slot_mats = world.vgeo_slice_materials(ent.vgeo);
        } else if (const renderer::MeshData* ms = world.mesh_source(ent.mesh)) {
            src = *ms;
            tri_src_slot.assign(src.indices.size() / 3u, 0u);
            src_slot_mats = {ent.material};
        } else {
            toast("Cannot edit '" + ent.name + "': no CPU copy of this mesh (dynamic or created before retention)");
            return false;
        }
        // Material slots = unique (source material, vertex colour). Vertex colour alpha is the procedural material
        // id of meshes without a texture material, so it must survive the round trip.
        struct SlotKey { u32 src; u32 r, g, b, a; bool operator==(const SlotKey&) const noexcept = default; };
        std::vector<SlotKey> keys;
        std::vector<u32> tri_slot(src.indices.size() / 3u, 0u);
        std::vector<Vec4> slot_colors;
        std::vector<renderer::MaterialId> slot_mats;
        auto bits = [](f32 x) { u32 u = 0; std::memcpy(&u, &x, sizeof(u)); return u; };
        for (usize t = 0; t < tri_slot.size(); ++t) {
            const renderer::Vertex& v0 = src.vertices[src.indices[t * 3]];
            const u32 ss = t < tri_src_slot.size() ? tri_src_slot[t] : 0u;
            const SlotKey k{ss, bits(v0.color.x), bits(v0.color.y), bits(v0.color.z), bits(v0.color.w)};
            auto it = std::find(keys.begin(), keys.end(), k);
            if (it == keys.end()) {
                if (keys.size() >= 32u) { tri_slot[t] = 0u; continue; } // cap draw items; extra colours fold into slot 0
                keys.push_back(k);
                slot_colors.push_back(v0.color);
                slot_mats.push_back(ss < src_slot_mats.size() ? src_slot_mats[ss] : ent.material);
                it = keys.end() - 1;
            }
            tri_slot[t] = static_cast<u32>(it - keys.begin());
        }
        Vec3 bmin{1e30f, 1e30f, 1e30f}, bmax{-1e30f, -1e30f, -1e30f};
        for (const auto& v : src.vertices) {
            bmin = {std::min(bmin.x, v.position.x), std::min(bmin.y, v.position.y), std::min(bmin.z, v.position.z)};
            bmax = {std::max(bmax.x, v.position.x), std::max(bmax.y, v.position.y), std::max(bmax.z, v.position.z)};
        }
        const f32 weld = std::max(math::length(bmax - bmin) * 1e-6f, 1e-7f);
        renderer::PolyMesh pm = renderer::PolyMesh::from_mesh_data_textured(src, weld, &tri_slot);
        if (pm.empty()) return false;
        pm.smooth_shading = true;
        pm.auto_smooth_angle_deg = 60.0f; // keeps hard edges of hard-surface assets, smooths organic ones
        pm.subdivision_levels = 0;

        push_undo("Convert to Editable Mesh " + ent.name); // Ctrl+Z restores the original (VGEO) asset
        ent.poly_mesh = std::move(pm);
        ent.poly_slot_colors = std::move(slot_colors);
        ent.poly_slot_materials = std::move(slot_mats);
        ent.poly_slot_meshes.clear();
        if (!ent.poly_slot_materials.empty() && ent.poly_slot_materials[0].valid()) ent.material = ent.poly_slot_materials[0];
        if (ent.poly_mesh->has_uvs()) ent.world_lock_uv = false; // use the asset's own UVs
        ent.vgeo = {};            // now drawn as regular editable meshes
        ent.mesh = {};            // never overwrite a mesh shared with other entities: upload fresh ones
        ent.is_static_village = false;
        sync_poly_mesh_to_gpu(ent, world);
        world.invalidate_contact_ao();
        return ent.mesh.id != 0;
    }

    [[nodiscard]] bool is_imported_model_entity(const CraftEntity& ent) const {
        if (ent.vgeo.valid() || !ent.source_path.empty()) return true;
        if (ent.group_id != 0u) {
            for (const auto& other : entities) {
                if (other.group_id == ent.group_id && (!other.source_path.empty() || other.vgeo.valid())) {
                    return true;
                }
            }
        }
        return false;
    }

    bool ensure_editable_poly_mesh(CraftEntity& ent, renderer::WorldRenderer& world) {
        if (ent.poly_mesh.has_value()) return true;
        // Protect non-mesh actors, physics/FX actors, static village, and imported 3D models from EVER turning into a cube!
        if (ent.kind != EntityKind::Mesh && ent.kind != EntityKind::Plane && ent.kind != EntityKind::GridBox) {
            toast("'" + ent.name + "' is not a mesh (light, camera, pawn, water, cloth, terrain) - nothing to edit");
            return false;
        }
        // Imported / VGEO / any other mesh: edit its real triangles (UVs, materials and colours preserved)
        if (ent.vgeo.valid() || is_imported_model_entity(ent)) {
            return convert_mesh_to_poly(ent, world);
        }
        const u32 mid = ent.mesh.id;
        // Simulation meshes are recognised by their mesh id (glass/liquid optics, water, FX): editing would detach them
        if (mid == m_cup_liquid_.id || mid == m_pour_stream_.id || mid == m_ice_.id || mid == m_cork_.id ||
            mid == m_puddle_.id || mid == m_light_.id || mid == m_cine_cam_.id || mid == m_fireball_.id ||
            mid == m_missile_.id || mid == m_crater_.id || mid == bm_water_.id) {
            toast("'" + ent.name + "' is driven by a simulation - edit a duplicate instead");
            return false;
        }
        if (mid == 0u || mid == m_bottle_.id || mid == bm_bottle_.id || mid == m_cup_.id || mid == bm_cup_.id ||
            mid == m_cup_liquid_.id || mid == m_pour_stream_.id || mid == m_ice_.id || mid == m_cork_.id ||
            mid == m_puddle_.id || mid == m_highway_ground_.id || mid == m_light_.id || mid == m_cine_cam_.id ||
            mid == m_fireball_.id || mid == m_missile_.id || mid == m_crater_.id || mid == bm_water_.id) {
            return false;
        }

        // Convert known editable primitives into their EXACT matching quad PolyMesh shape (NEVER blindly into a cube!)
        renderer::PolyMesh pm;
        if (ent.kind == EntityKind::Plane || mid == m_plane_.id || mid == m_limestone_tile_.id || mid == m_limestone_floor_.id) {
            pm = renderer::PolyMesh::make_plane(std::max(1.0f, ent.half_extents.x * 2.0f),
                                                std::max(1.0f, ent.half_extents.z * 2.0f));
        } else if (mid == m_pillar_.id) {
            const f32 rad = std::max(0.08f, std::max(ent.half_extents.x, ent.half_extents.z));
            const f32 h = std::max(0.2f, ent.half_extents.y * 2.0f);
            pm = renderer::PolyMesh::make_cylinder(16u, rad, h);
            pm.smooth_shading = true;
            for (Vec3& v : pm.vertices) v += Vec3{ent.local_center.x, ent.local_center.y - h * 0.5f, ent.local_center.z};
        } else if (mid == m_test_sphere_.id || mid == bm_sphere_.id) {
            const f32 rad = std::max({0.1f, ent.half_extents.x, ent.half_extents.y, ent.half_extents.z});
            pm = renderer::PolyMesh::from_mesh_data(benchmark::make_hero_sphere(rad, 20, 14), 1e-3f);
            pm.smooth_shading = true;
            for (Vec3& v : pm.vertices) v += ent.local_center;
        } else if (mid == m_boulder_.id || mid == m_moss_.id) {
            pm = renderer::PolyMesh::from_mesh_data(
                make_pbr_boulder(std::max(0.15f, ent.half_extents.x),
                                 std::max(0.15f, ent.half_extents.y),
                                 std::max(0.15f, ent.half_extents.z)), 1e-3f);
            pm.smooth_shading = true;
            for (Vec3& v : pm.vertices) v += Vec3{ent.local_center.x, ent.local_center.y - ent.half_extents.y, ent.local_center.z};
        } else if (mid == m_wall_blk_.id || mid == m_crate_.id || mid == m_slab_.id || mid == m_plaster_.id ||
                   mid == bm_cube_.id) {
            pm = renderer::PolyMesh::make_box(std::max(0.2f, ent.half_extents.x * 2.0f),
                                              std::max(0.2f, ent.half_extents.y * 2.0f),
                                              std::max(0.2f, ent.half_extents.z * 2.0f));
            for (Vec3& v : pm.vertices) v += ent.local_center;
        } else {
            // Any other custom mesh (bottle, highway, generated geometry...): convert its real triangles
            return convert_mesh_to_poly(ent, world);
        }
        if (pm.empty()) return false;
        ent.poly_mesh = std::move(pm);
        ent.is_static_village = false;
        ent.mesh = world.upload(ent.poly_mesh->to_mesh_data());
        ent.poly_mesh->compute_bounds(ent.local_center, ent.half_extents);
        world.invalidate_contact_ao();
        return true;
    }

    void enter_mesh_edit_mode(renderer::WorldRenderer& world, Vec3 fallback_spawn_pos = {0.0f, 1.5f, 0.0f}) {
        // If an entity IS selected, either edit its real PolyMesh shape or protect it (NEVER overwrite into a cube or spawn a surprise cube!)
        if (selected >= 0 && selected < static_cast<int>(entities.size())) {
            auto& ent = entities[static_cast<usize>(selected)];
            if (!ensure_editable_poly_mesh(ent, world)) {
                return; // ensure_editable_poly_mesh already explained why
            }
        } else {
            // Nothing selected -> NEVER spawn a surprise box into the scene!
            (void)fallback_spawn_pos;
            toast("Select an object first to enter Edit Mode [Tab]");
            return;
        }
        mesh_edit.active = true;
        mesh_edit.op_mode = MeshOpMode::None;
        mesh_edit.clear_selection();
        mesh_edit.undo_stack.clear();
        mesh_edit.redo_stack.clear();
        inspector_tab = InspectorTab::Model;
        right_panel_open = true;
        inspect_sky = false;
        inspect_camera = false;
        active_gizmo_axis_ = -1;
        if (selected >= 0 && selected < static_cast<int>(entities.size()) && entities[static_cast<usize>(selected)].poly_mesh) {
            const auto& epm = *entities[static_cast<usize>(selected)].poly_mesh;
            toast(std::format("Edit Mode [Tab]: {} faces, {} verts - 1 Vert  2 Edge  3 Face | E Extrude  I Inset  Ctrl+R Loop Cut{}",
                              epm.faces.size(), epm.vertices.size(),
                              epm.faces.size() > 300000u ? "  (dense mesh: edits are slower)" : ""));
        }
    }

    void cancel_mesh_modal(renderer::WorldRenderer& world) {
        if (mesh_edit.op_mode == MeshOpMode::ExtrudeDrag || mesh_edit.op_mode == MeshOpMode::ScaleDrag ||
            mesh_edit.op_mode == MeshOpMode::GrabDrag || mesh_edit.op_mode == MeshOpMode::RotateDrag ||
            mesh_edit.op_mode == MeshOpMode::InsetDrag || mesh_edit.op_mode == MeshOpMode::BevelDrag) {
            if (selected >= 0 && selected < static_cast<int>(entities.size())) {
                CraftEntity& ent = entities[static_cast<usize>(selected)];
                if (ent.poly_mesh.has_value() && !mesh_edit.modal_cancel_snapshot.empty()) {
                    ent.poly_mesh = mesh_edit.modal_cancel_snapshot;
                    if (!mesh_edit.undo_stack.empty()) mesh_edit.undo_stack.pop_back();
                    sync_poly_mesh_to_gpu(ent, world);
                }
            }
            mesh_edit.op_mode = MeshOpMode::None;
            toast("Cancelled transform");
        } else if (mesh_edit.op_mode == MeshOpMode::LoopCut || mesh_edit.op_mode == MeshOpMode::ExtrudeMenu) {
            mesh_edit.op_mode = MeshOpMode::None;
        }
    }

    void exit_mesh_edit_mode() {
        if (!mesh_edit.active) return;
        mesh_edit.active = false;
        mesh_edit.op_mode = MeshOpMode::None;
        mesh_edit.isolate_view = false;
        mesh_edit.clear_selection();
        if (inspector_tab == InspectorTab::Model) {
            inspector_tab = InspectorTab::Object;
        }
        toast("Returned to Game/Scene Editor (Object Mode)");
    }

    void toggle_mesh_edit_mode(renderer::WorldRenderer& world, Vec3 fallback_spawn_pos = {0.0f, 1.5f, 0.0f}) {
        if (mesh_edit.active) {
            exit_mesh_edit_mode();
        } else {
            enter_mesh_edit_mode(world, fallback_spawn_pos);
        }
    }

    void push_mesh_undo(const renderer::PolyMesh& pm) {
        mesh_edit.undo_stack.push_back(pm);
        if (mesh_edit.undo_stack.size() > 40) {
            mesh_edit.undo_stack.erase(mesh_edit.undo_stack.begin());
        }
        mesh_edit.redo_stack.clear();
    }

    bool mesh_undo(renderer::WorldRenderer& world) {
        if (!mesh_edit.active || mesh_edit.undo_stack.empty() ||
            selected < 0 || selected >= static_cast<int>(entities.size())) return false;
        CraftEntity& ent = entities[static_cast<usize>(selected)];
        if (!ent.poly_mesh.has_value()) return false;
        mesh_edit.redo_stack.push_back(*ent.poly_mesh);
        ent.poly_mesh = std::move(mesh_edit.undo_stack.back());
        mesh_edit.undo_stack.pop_back();
        mesh_edit.clear_selection();
        sync_poly_mesh_to_gpu(ent, world);
        toast("Mesh Undo");
        return true;
    }

    bool mesh_redo(renderer::WorldRenderer& world) {
        if (!mesh_edit.active || mesh_edit.redo_stack.empty() ||
            selected < 0 || selected >= static_cast<int>(entities.size())) return false;
        CraftEntity& ent = entities[static_cast<usize>(selected)];
        if (!ent.poly_mesh.has_value()) return false;
        mesh_edit.undo_stack.push_back(*ent.poly_mesh);
        ent.poly_mesh = std::move(mesh_edit.redo_stack.back());
        mesh_edit.redo_stack.pop_back();
        mesh_edit.clear_selection();
        sync_poly_mesh_to_gpu(ent, world);
        toast("Mesh Redo");
        return true;
    }

    [[nodiscard]] std::vector<u32> mesh_selected_vertex_indices(const renderer::PolyMesh& pm) const {
        std::vector<u32> out;
        auto add = [&](u32 vi) {
            if (vi < pm.vertices.size() && std::find(out.begin(), out.end(), vi) == out.end()) {
                out.push_back(vi);
            }
        };
        if (mesh_edit.select_mode == MeshSelectMode::Vertex) {
            for (u32 vi : mesh_edit.sel_verts) add(vi);
        } else if (mesh_edit.select_mode == MeshSelectMode::Edge) {
            for (const auto& e : mesh_edit.sel_edges) { add(e.a); add(e.b); }
        } else {
            for (u32 fi : mesh_edit.sel_faces) {
                if (fi < pm.faces.size()) {
                    for (u32 vi : pm.faces[fi].verts) add(vi);
                }
            }
        }
        return out;
    }

    [[nodiscard]] std::vector<renderer::PolyEdge> mesh_selected_edges_or_face_edges(const renderer::PolyMesh& pm) const {
        if (mesh_edit.select_mode == MeshSelectMode::Edge && !mesh_edit.sel_edges.empty()) {
            return mesh_edit.sel_edges;
        }
        std::vector<renderer::PolyEdge> out;
        if (mesh_edit.select_mode == MeshSelectMode::Face && !mesh_edit.sel_faces.empty()) {
            for (u32 fi : mesh_edit.sel_faces) {
                if (fi >= pm.faces.size()) continue;
                const auto& fv = pm.faces[fi].verts;
                for (usize i = 0; i < fv.size(); ++i) {
                    const auto e = renderer::PolyEdge::make(fv[i], fv[(i + 1) % fv.size()]);
                    if (std::find(out.begin(), out.end(), e) == out.end()) out.push_back(e);
                }
            }
        } else {
            // Fallback: bevel all edges of the mesh if nothing specific is selected
            out = pm.unique_edges();
        }
        return out;
    }

    void apply_mesh_extrude(renderer::WorldRenderer& world) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;
        CraftEntity& ent = entities[static_cast<usize>(selected)];
        if (!ent.poly_mesh.has_value() || mesh_edit.sel_faces.empty()) {
            toast("Select 1+ Face first (Mode 3) to Extrude [E]");
            return;
        }
        push_mesh_undo(*ent.poly_mesh);
        auto res = ent.poly_mesh->extrude_faces(mesh_edit.sel_faces, mesh_edit.extrude_dist);
        if (res.ok) {
            mesh_edit.select_mode = MeshSelectMode::Face;
            mesh_edit.sel_faces = std::move(res.new_faces);
            sync_poly_mesh_to_gpu(ent, world);
            toast(std::format("Extruded {:.2f}m ({} faces)", mesh_edit.extrude_dist, ent.poly_mesh->faces.size()));
        }
    }

    void apply_mesh_inset(renderer::WorldRenderer& world) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;
        CraftEntity& ent = entities[static_cast<usize>(selected)];
        if (!ent.poly_mesh.has_value() || mesh_edit.sel_faces.empty()) {
            toast("Select 1+ Face first (Mode 3) to Inset [I]");
            return;
        }
        push_mesh_undo(*ent.poly_mesh);
        auto res = ent.poly_mesh->inset_faces(mesh_edit.sel_faces, mesh_edit.inset_thickness, mesh_edit.inset_depth);
        if (res.ok) {
            mesh_edit.select_mode = MeshSelectMode::Face;
            mesh_edit.sel_faces = std::move(res.new_faces);
            sync_poly_mesh_to_gpu(ent, world);
            toast(std::format("Inset Face ({:.0f}%)", mesh_edit.inset_thickness * 100.0f));
        }
    }

    void apply_mesh_bevel(renderer::WorldRenderer& world) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;
        CraftEntity& ent = entities[static_cast<usize>(selected)];
        if (!ent.poly_mesh.has_value()) return;
        const auto edges = mesh_selected_edges_or_face_edges(*ent.poly_mesh);
        if (edges.empty()) return;
        push_mesh_undo(*ent.poly_mesh);
        auto res = ent.poly_mesh->bevel_edges(edges, mesh_edit.bevel_width, mesh_edit.bevel_segments);
        if (res.ok) {
            mesh_edit.clear_selection();
            mesh_edit.select_mode = MeshSelectMode::Face;
            mesh_edit.sel_faces = std::move(res.new_faces);
            sync_poly_mesh_to_gpu(ent, world);
            toast(std::format("Beveled {} edges ({} segs)", edges.size(), mesh_edit.bevel_segments));
        }
    }

    void apply_mesh_subdivide(renderer::WorldRenderer& world) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;
        CraftEntity& ent = entities[static_cast<usize>(selected)];
        if (!ent.poly_mesh.has_value()) return;
        push_mesh_undo(*ent.poly_mesh);
        auto res = ent.poly_mesh->subdivide_faces(mesh_edit.sel_faces, mesh_edit.subdivide_cuts);
        if (res.ok) {
            mesh_edit.clear_selection();
            mesh_edit.select_mode = MeshSelectMode::Face;
            mesh_edit.sel_faces = std::move(res.new_faces);
            sync_poly_mesh_to_gpu(ent, world);
            toast(std::format("Subdivided ({} faces total)", ent.poly_mesh->faces.size()));
        }
    }

    // Smart Retopology: rebuilds the selected mesh as clean, evenly spaced quads.
    // Voxel SDF + dual contouring, QEF sharp features, surface projection and UV transfer.
    void apply_mesh_retopo(renderer::WorldRenderer& world) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;
        CraftEntity& ent = entities[static_cast<usize>(selected)];
        // Works outside Edit Mode: imported / primitive meshes are converted to an editable mesh automatically.
        if (!ent.poly_mesh.has_value() && !ensure_editable_poly_mesh(ent, world)) return;
        if (!ent.poly_mesh.has_value() || ent.poly_mesh->empty()) {
            toast("Retopology: select a mesh object first");
            return;
        }
        renderer::RetopoSettings s;
        s.voxel_size = mesh_edit.retopo_voxel;
        s.max_resolution = 128;
        s.adaptivity = mesh_edit.retopo_adaptivity;
        s.target_faces = mesh_edit.retopo_target;
        s.preserve_sharp = mesh_edit.retopo_preserve_sharp;
        s.project_to_surface = true;
        s.symmetry_x = mesh_edit.retopo_symmetry;
        s.transfer_uvs = true;
        s.relax_iterations = 4;

        const u32 before_faces = static_cast<u32>(ent.poly_mesh->faces.size());
        const u32 before_verts = static_cast<u32>(ent.poly_mesh->vertices.size());
        toast(std::format("Smart Retopo: analysing {} faces / {} verts...", before_faces, before_verts));

        renderer::RetopoResult res = renderer::smart_retopology(*ent.poly_mesh, s);
        if (!res.ok || res.mesh.empty()) {
            toast("Smart Retopo failed: no closed surface found");
            return;
        }

        if (!mesh_edit.active) push_undo("Smart Retopo " + ent.name); // Ctrl+Z outside Edit Mode
        push_mesh_undo(*ent.poly_mesh);
        ent.poly_mesh = std::move(res.mesh);
        mesh_edit.last_retopo_stats = res.stats;
        mesh_edit.clear_selection();
        mesh_edit.select_mode = MeshSelectMode::Face;
        sync_poly_mesh_to_gpu(ent, world);
        toast(std::format("Smart Retopo: {} -> {} faces ({} quads) | {} verts | err {:.2f} mm | {:.0f} ms",
                          before_faces, res.stats.output_faces, res.stats.output_quads,
                          res.stats.output_verts, res.stats.mean_error * 1000.0f,
                          res.stats.elapsed_ms));
    }

    void open_retopo_window() {
        win_retopo_.open = true;
        win_retopo_.minimized = false;
        win_retopo_.z_order = ++floating_z_counter_;
    }

    // Smart Retopo floating menu: works on any selected mesh, no Edit Mode needed.
    void draw_retopo_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                            f32 sc, bool focused, bool lmb_dbl) {
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col_green = theme.positive;
        const Vec4 col_accent = theme.accent;
        if (!uictx.begin_floating_window(win_retopo_, "Smart Retopology", renderer::UiIcon::Grid, col_green,
                                         floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }
        const bool has_sel = selected >= 0 && selected < static_cast<int>(entities.size());
        const f32 bx = uictx.x;
        if (has_sel) {
            const CraftEntity& e = entities[static_cast<usize>(selected)];
            ui.text(bx, uictx.y, e.name, 12.0f * sc, theme.text);
            uictx.y += 16.0f * sc;
            if (e.poly_mesh.has_value()) {
                ui.text(bx, uictx.y, std::format("{} faces | {} verts", e.poly_mesh->faces.size(), e.poly_mesh->vertices.size()),
                        10.5f * sc, theme.muted_text);
            } else {
                ui.text(bx, uictx.y, "Converted to editable mesh automatically", 10.5f * sc, theme.muted_text);
            }
            uictx.y += 16.0f * sc;
        } else {
            ui.text(bx, uictx.y, "Select a mesh object in the viewport", 11.0f * sc, theme.muted_text);
            uictx.y += 18.0f * sc;
        }
        uictx.separator();
        uictx.property_slider(6120, "Quad Size (0=auto)", mesh_edit.retopo_voxel, 0.0f, 0.30f, col_accent, "%.3f m");
        f32 ad = mesh_edit.retopo_adaptivity;
        if (uictx.property_slider(6121, "Adaptivity", ad, 0.0f, 1.0f, col_accent, "%.2f")) {
            mesh_edit.retopo_adaptivity = std::clamp(ad, 0.0f, 1.0f);
        }
        f32 tf = static_cast<f32>(mesh_edit.retopo_target);
        if (uictx.property_slider(6122, "Target Faces (0=auto)", tf, 0.0f, 30000.0f, col_accent, "%.0f")) {
            mesh_edit.retopo_target = static_cast<u32>(std::clamp(std::round(tf), 0.0f, 300000.0f));
        }
        uictx.toggle_row("Preserve Hard Edges", mesh_edit.retopo_preserve_sharp, col_accent);
        uictx.toggle_row("Symmetry X", mesh_edit.retopo_symmetry, col_accent);
        uictx.y += 4.0f * sc;
        if (uictx.button_at(bx, uictx.y, uictx.w, 30.0f * sc, "RETOPOLOGIZE", false, col_green, 12.0f,
                            "Rebuild the selected mesh as clean, evenly spaced quads (UVs kept)")) {
            apply_mesh_retopo(world);
        }
        uictx.y += 36.0f * sc;
        const auto& rs = mesh_edit.last_retopo_stats;
        if (rs.output_faces > 0) {
            ui.text(bx, uictx.y, std::format("{} quads | {} tris | {:.1f} ms", rs.output_quads, rs.output_tris, rs.elapsed_ms),
                    10.5f * sc, theme.muted_text);
            uictx.y += 14.0f * sc;
            ui.text(bx, uictx.y, std::format("mean error {:.2f} mm", rs.mean_error * 1000.0f), 10.5f * sc, theme.muted_text);
            uictx.y += 14.0f * sc;
        }
        uictx.end_floating_window(win_retopo_);
    }

    void apply_mesh_delete(renderer::WorldRenderer& world) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;
        CraftEntity& ent = entities[static_cast<usize>(selected)];
        if (!ent.poly_mesh.has_value() || mesh_edit.sel_faces.empty()) {
            toast("Select Face(s) to Delete [X]");
            return;
        }
        if (mesh_edit.sel_faces.size() >= ent.poly_mesh->faces.size()) {
            toast("Cannot delete all faces of a mesh");
            return;
        }
        push_mesh_undo(*ent.poly_mesh);
        if (ent.poly_mesh->delete_faces(mesh_edit.sel_faces)) {
            mesh_edit.clear_selection();
            sync_poly_mesh_to_gpu(ent, world);
            toast("Deleted selected faces (opening created)");
        }
    }

    void apply_mesh_fill(renderer::WorldRenderer& world) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;
        CraftEntity& ent = entities[static_cast<usize>(selected)];
        if (!ent.poly_mesh.has_value()) return;
        const auto verts = mesh_selected_vertex_indices(*ent.poly_mesh);
        if (verts.size() < 3) {
            toast("Select 3+ Vertices or 2+ Edges to Fill Face [F]");
            return;
        }
        push_mesh_undo(*ent.poly_mesh);
        auto res = ent.poly_mesh->fill_face(verts);
        if (res.ok) {
            mesh_edit.select_mode = MeshSelectMode::Face;
            mesh_edit.sel_faces = std::move(res.new_faces);
            sync_poly_mesh_to_gpu(ent, world);
            toast("Filled new face");
        }
    }

    // ---- PRO SCULPTABLE TERRAIN RUNTIME HELPERS ----
    static Vec4 terrain_vertex_color(const world::TerrainVertexSample& s, world::TerrainShaderMode mode) noexcept {
        if (mode == world::TerrainShaderMode::WorldAlpine) {
            return renderer::material_color(renderer::Material::Terrain, {1.0f, 1.0f, 1.0f});
        }
        // PaintedBiome & PbrMaterial: Dirt shader multiplies vcolor.rgb by 3D world-space fBM + bump!
        const Vec3 rgb = (mode == world::TerrainShaderMode::PbrMaterial) ? Vec3{1.0f, 1.0f, 1.0f} : s.biome_rgb;
        return renderer::material_color(renderer::Material::Dirt, rgb);
    }

    void clear_terrain_runtimes() noexcept {
        terrain_runtimes_.clear();
        terrain_sculpt_.active = false;
        terrain_sculpt_.hover_valid = false;
        terrain_sculpt_.stroke_active = false;
        terrain_sculpt_.ramp_dragging = false;
        rose_active_ = false;
        rose_prop_live_ = false;
        rose_mist_.drops.clear();
        for (auto& [eg, em] : rigid_emitters_) {
            if (em) em->clear_local_only();
        }
        rigid_emitters_.clear();
        disintegrators_.clear();
        dis_gpu_meshes_.clear();
        emitter_sparks_.clear();
        dis_mist_particles_.clear();
    }

    void update_terrain_bounds(CraftEntity& e, const world::TerrainHeightfield& hf) noexcept {
        const f32 hmin = hf.min_height();
        const f32 hmax = hf.max_height();
        const f32 hmid = 0.5f * (hmin + hmax);
        const f32 hhalf = std::max(2.0f, 0.5f * (hmax - hmin) + 1.0f);
        e.local_center = {0.0f, hmid, 0.0f};
        e.half_extents = {hf.size() * 0.5f, hhalf, hf.size() * 0.5f};
    }

    TerrainRuntime* ensure_terrain_runtime(renderer::WorldRenderer& world, CraftEntity& e) {
        if (e.kind != EntityKind::Terrain) return nullptr;
        if (e.guid == 0u) e.guid = next_entity_guid_++;
        auto it = terrain_runtimes_.find(e.guid);
        if (it == terrain_runtimes_.end()) {
            TerrainRuntime tr{};
            const u32 grid = std::clamp(e.terrain->grid, world::TerrainHeightfield::kMinGrid,
                                        world::TerrainHeightfield::kMaxGrid);
            tr.hf.init(grid, e.terrain->size);
            tr.hf.generate_preset(e.terrain->preset, e.terrain->amp, e.terrain->freq, e.terrain->seed);
            it = terrain_runtimes_.emplace(e.guid, std::move(tr)).first;
            rebuild_terrain_mesh(world, e, true);
        }
        return &it->second;
    }

    void rebuild_terrain_mesh(renderer::WorldRenderer& world, CraftEntity& e, bool force_reupload = false) {
        if (e.kind != EntityKind::Terrain) return;
        if (e.guid == 0u) e.guid = next_entity_guid_++;
        auto it = terrain_runtimes_.find(e.guid);
        if (it == terrain_runtimes_.end()) {
            (void)ensure_terrain_runtime(world, e);
            return;
        }
        TerrainRuntime& tr = it->second;
        e.terrain->grid = tr.hf.grid();
        e.terrain->size = tr.hf.size();
        e.terrain->alpine_shader = (e.terrain->shader_mode != world::TerrainShaderMode::PbrMaterial);

        std::vector<u32> indices;
        tr.hf.build_mesh_samples(tr.samples, indices);
        tr.gpu_verts.resize(tr.samples.size());
        for (usize i = 0; i < tr.samples.size(); ++i) {
            const auto& s = tr.samples[i];
            tr.gpu_verts[i] = renderer::Vertex{s.position, s.normal, terrain_vertex_color(s, e.terrain->shader_mode), s.uv, s.tangent};
        }

        const bool need_new_gpu_mesh = force_reupload || e.mesh.id == 0u || tr.uploaded_grid != tr.hf.grid();
        if (need_new_gpu_mesh) {
            renderer::MeshData md;
            md.vertices = tr.gpu_verts;
            md.indices = std::move(indices);
            e.mesh = world.upload_dynamic(md);
            tr.uploaded_grid = tr.hf.grid();
        } else {
            world.update_vertices(e.mesh, tr.gpu_verts);
        }
        tr.uploaded_shader_mode = e.terrain->shader_mode;
        update_terrain_bounds(e, tr.hf);
    }

    void sync_terrain_dirty(renderer::WorldRenderer& world, CraftEntity& e, const world::TerrainDirtyRect& dirty) {
        if (!dirty.valid || e.kind != EntityKind::Terrain) return;
        auto it = terrain_runtimes_.find(e.guid);
        if (it == terrain_runtimes_.end()) return;
        TerrainRuntime& tr = it->second;
        if (tr.samples.size() != tr.hf.vertex_count() || tr.gpu_verts.size() != tr.samples.size() ||
            tr.uploaded_grid != tr.hf.grid() || e.mesh.id == 0u) {
            rebuild_terrain_mesh(world, e, true);
            return;
        }
        tr.hf.update_mesh_samples(tr.samples, dirty);
        const u32 grid = tr.hf.grid();
        const u32 x0 = (dirty.min_x > 1u) ? (dirty.min_x - 1u) : 0u;
        const u32 x1 = std::min(grid - 1u, dirty.max_x + 1u);
        const u32 z0 = (dirty.min_z > 1u) ? (dirty.min_z - 1u) : 0u;
        const u32 z1 = std::min(grid - 1u, dirty.max_z + 1u);
        for (u32 iz = z0; iz <= z1; ++iz) {
            for (u32 ix = x0; ix <= x1; ++ix) {
                const usize idx = static_cast<usize>(iz) * grid + ix;
                const auto& s = tr.samples[idx];
                tr.gpu_verts[idx] = renderer::Vertex{s.position, s.normal, terrain_vertex_color(s, e.terrain->shader_mode), s.uv, s.tangent};
            }
        }
        world.update_vertices(e.mesh, tr.gpu_verts);
        update_terrain_bounds(e, tr.hf);
    }

    bool terrain_sculpt_undo(renderer::WorldRenderer& world, bool is_redo) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return false;
        auto& ent = entities[static_cast<usize>(selected)];
        if (ent.kind != EntityKind::Terrain) return false;
        auto* tr = ensure_terrain_runtime(world, ent);
        if (!tr) return false;
        const bool ok = is_redo ? tr->hf.redo() : tr->hf.undo();
        if (!ok) {
            toast(is_redo ? "Terrain Redo stack empty" : "Terrain Undo stack empty");
            return true;
        }
        rebuild_terrain_mesh(world, ent, tr->uploaded_grid != tr->hf.grid());
        world.invalidate_contact_ao();
        scene_dirty = true;
        toast(is_redo ? "Terrain Stroke Redone" : "Terrain Stroke Undone");
        return true;
    }

    // Spawn a 3D Pro Sculptable & Paintable Terrain
    int spawn_terrain(renderer::WorldRenderer& world, Vec3 pos = {0.0f, -0.35f, -12.0f},
                      f32 amp = 16.0f, f32 freq = 0.032f, f32 seed = 42.0f, bool alpine = true) {
        push_undo();
        CraftEntity e;
        e.guid = next_entity_guid_++;
        e.name = std::format("Terrain_{:02d}", static_cast<int>(entities.size()) + 1);
        e.kind = EntityKind::Terrain;
        e.terrain->size = 120.0f;
        e.terrain->amp = amp;
        e.terrain->freq = freq;
        e.terrain->seed = seed;
        e.terrain->grid = 129u;
        e.terrain->preset = world::TerrainPreset::Alpine;
        e.terrain->shader_mode = alpine ? world::TerrainShaderMode::PaintedBiome : world::TerrainShaderMode::PbrMaterial;
        e.terrain->alpine_shader = alpine;
        e.material = mats_.dirt_road;
        e.position = pos;
        e.scale = {1.0f, 1.0f, 1.0f};
        e.pom_depth = 0.018f;
        e.casts_shadow = true;
        e.has_collider = false;
        e.world_lock_uv = false;
        entities.push_back(std::move(e));
        selected = static_cast<int>(entities.size()) - 1;
        (void)ensure_terrain_runtime(world, entities[static_cast<usize>(selected)]);
        inspect_sky = false;
        world.invalidate_contact_ao();
        toast("Added Pro Sculptable Terrain (120m, 129x129)");
        return selected;
    }

    // Spawn a Live Draggable 3D Point Light Orb
    int spawn_point_light(renderer::WorldRenderer& world, Vec3 pos = {0.0f, 2.4f, 0.0f}) {
        push_undo();
        CraftEntity e;
        e.name = std::format("Point_Light_{:02d}", static_cast<int>(entities.size()) + 1);
        e.kind = EntityKind::PointLight;
        e.mesh = m_light_;
        e.material = {};
        e.position = pos;
        e.scale = {1.0f, 1.0f, 1.0f};
        e.local_center = {0, 0, 0};
        e.half_extents = {0.35f, 0.35f, 0.35f};
        e.light->color = {1.0f, 0.68f, 0.30f};
        e.light->intensity = 18.0f;
        e.light->range = 18.0f;
        e.casts_shadow = false;
        e.has_collider = false;
        e.pom_depth = 0.0f;
        entities.push_back(std::move(e));
        selected = static_cast<int>(entities.size()) - 1;
        inspect_sky = false;
        world.invalidate_shadows();
        toast("Added 3D Point Light (drag with Gizmo!)");
        return selected;
    }

    // ---- NEW TOOLS: GERSTNER WATER, VERLET CLOTH, DESTRUCTIBLE BRICK WALL & 3D SPATIAL AUDIO ----
    void play_spatial_ping(const Vec3& src_pos, f32 gain_mult = 1.0f) {
        if (!impact_clip_) {
            auto clip = std::make_shared<audio::AudioClip>();
            clip->sample_rate = 48000;
            clip->mono_samples.resize(12000); // 250ms punchy impact + resonant decay
            for (usize i = 0; i < clip->mono_samples.size(); ++i) {
                const f32 t = static_cast<f32>(i) / 48000.0f;
                const f32 env = std::exp(-t * 16.0f);
                const f32 thump = std::sin(2.0f * math::kPi * (140.0f - 70.0f * t) * t);
                const f32 chime = 0.45f * std::sin(2.0f * math::kPi * 440.0f * t) * std::exp(-t * 10.0f);
                clip->mono_samples[i] = (thump * 0.7f + chime) * env;
            }
            impact_clip_ = std::move(clip);
        }
        audio::AudioSource src{};
        src.position = src_pos;
        src.gain = std::clamp(audio_gain * gain_mult, 0.05f, 2.5f);
        src.reference_distance = 2.0f;
        src.max_distance = 80.0f;
        (void)audio_world_.play(impact_clip_, src);
    }

    void play_missile_whistle(const Vec3& src_pos) {
        if (!sfx_enabled_) return;
        if (!whistle_clip_) {
            auto clip = std::make_shared<audio::AudioClip>();
            clip->sample_rate = 48000;
            constexpr usize N = 48000; // 1.0s incoming Doppler scream + jet hiss
            clip->mono_samples.resize(N);
            f32 phase = 0.0f;
            u32 rng = 0x1337CAFEu;
            for (usize i = 0; i < N; ++i) {
                const f32 t = static_cast<f32>(i) / 48000.0f;
                const f32 freq = 1480.0f * std::exp(-t * 1.45f) + 280.0f;
                phase += 2.0f * math::kPi * freq / 48000.0f;
                rng = rng * 1664525u + 1013904223u;
                const f32 wn = (static_cast<f32>(rng >> 8) / 8388608.0f) - 1.0f;
                const f32 env = std::min(1.0f, t * 8.0f) * (0.45f + 0.55f * t);
                clip->mono_samples[i] = (std::sin(phase) * 0.42f + std::sin(phase * 1.5f) * 0.16f + wn * 0.28f) * env * 0.65f;
            }
            whistle_clip_ = std::move(clip);
        }
        audio::AudioSource src{};
        src.position = src_pos;
        src.gain = 1.15f;
        src.reference_distance = 12.0f;
        src.max_distance = 180.0f;
        (void)audio_world_.play(whistle_clip_, src);
    }

    void play_explosion_boom(const Vec3& src_pos, f32 power = 1.0f) {
        if (!sfx_enabled_) return;
        if (!boom_clip_) {
            auto clip = std::make_shared<audio::AudioClip>();
            clip->sample_rate = 48000;
            constexpr usize N = 48000 * 3; // 3.0s UEDS multi-layer explosion: sub-bass punch + crack + rumble
            clip->mono_samples.resize(N);
            f32 sub_ph = 0.0f;
            f32 lp1 = 0.0f, lp2 = 0.0f;
            u32 rng = 0xDEADBEEFu;
            for (usize i = 0; i < N; ++i) {
                const f32 t = static_cast<f32>(i) / 48000.0f;
                rng = rng * 1664525u + 1013904223u;
                const f32 wn = (static_cast<f32>(rng >> 8) / 8388608.0f) - 1.0f;
                // 1) Sub-bass punch: 95Hz -> 24Hz exponential pitch drop
                const f32 sub_f = 24.0f + 72.0f * std::exp(-t * 9.5f);
                sub_ph += 2.0f * math::kPi * sub_f / 48000.0f;
                const f32 punch = std::sin(sub_ph) * std::exp(-t * 2.8f) * 0.95f;
                // 2) Supersonic crack transient (0..70ms)
                const f32 crack = wn * std::exp(-t * 36.0f) * 0.90f;
                // 3) Deep low-pass urban rumble (2-pole cascaded LP noise)
                lp1 += (wn - lp1) * 0.045f;
                lp2 += (lp1 - lp2) * 0.032f;
                const f32 rumble = lp2 * 4.8f * std::exp(-t * 1.15f) * std::min(1.0f, t * 25.0f);
                clip->mono_samples[i] = std::tanh((punch + crack + rumble) * 1.35f);
            }
            boom_clip_ = std::move(clip);
        }
        audio::AudioSource src{};
        src.position = src_pos;
        src.gain = std::clamp(1.6f * power, 0.4f, 2.8f);
        src.reference_distance = 16.0f;
        src.max_distance = 220.0f;
        (void)audio_world_.play(boom_clip_, src);
    }

    void play_debris_cascade(const Vec3& src_pos) {
        if (!sfx_enabled_) return;
        if (!debris_clip_) {
            auto clip = std::make_shared<audio::AudioClip>();
            clip->sample_rate = 48000;
            constexpr usize N = 48000 * 2; // 2.0s cascading concrete/rock hits + glass tinkles
            clip->mono_samples.resize(N, 0.0f);
            u32 rng = 0x517CC1B7u;
            auto rf = [&]() { rng = rng * 1664525u + 1013904223u; return static_cast<f32>(rng >> 8) / 16777216.0f; };
            for (int hit = 0; hit < 28; ++hit) {
                const usize start = static_cast<usize>((0.18f + rf() * 1.45f) * 48000.0f);
                const f32 amp = (0.14f + 0.36f * rf()) * (1.0f - static_cast<f32>(hit) / 36.0f);
                const bool glass = (hit % 3 == 0);
                const f32 f0 = glass ? (1800.0f + rf() * 2400.0f) : (95.0f + rf() * 160.0f);
                const f32 dec = glass ? 45.0f : 26.0f;
                for (usize k = 0; k < 5500 && start + k < N; ++k) {
                    const f32 t = static_cast<f32>(k) / 48000.0f;
                    const f32 n = (rf() * 2.0f - 1.0f) * 0.45f;
                    const f32 tone = std::sin(2.0f * math::kPi * f0 * t);
                    clip->mono_samples[start + k] += (tone * 0.65f + n) * std::exp(-t * dec) * amp;
                }
            }
            for (f32& s : clip->mono_samples) s = std::tanh(s);
            debris_clip_ = std::move(clip);
        }
        audio::AudioSource src{};
        src.position = src_pos;
        src.gain = 1.05f;
        src.reference_distance = 12.0f;
        src.max_distance = 160.0f;
        (void)audio_world_.play(debris_clip_, src);
    }

    int spawn_glass_bottle(renderer::WorldRenderer& world, math::Vec3 pos) {
        push_undo();
        liquid_cfg_ = physics::LiquidConfig{};
        liquid_cfg_.inner_radius = 0.0408f; // matches exact Glass Bottle (10).html Rin(body) * 0.075
        liquid_cfg_.inner_height = 0.195f;  // up to shoulder start
        liquid_cfg_.fill = 0.62f;
        liquid_sim_.reset(liquid_cfg_);
        liquid_sim_.set_ice_count(0);
        ui_pour_tilt_ = 0.0f;
        pour_tilt_cur_ = 0.0f;
        cup_fill_ = 0.28f;
        bottle_base_pos_ = pos;

        constexpr f32 kSpawnScale = 3.5f; // ~1.0m hero showcase height on the floor
        const Vec3 sc_vec{kSpawnScale, kSpawnScale, kSpawnScale};

        CraftEntity b;
        b.name = "GlassBottle";
        b.kind = EntityKind::Mesh;
        b.mesh = m_bottle_;
        b.material = {};
        b.position = pos;
        b.scale = sc_vec;
        b.local_center = {0.0f, 0.145f, 0.0f};
        b.half_extents = {0.046f, 0.145f, 0.046f};
        b.pom_depth = 0.0f;
        b.world_lock_uv = false;
        b.casts_shadow = true;
        b.has_collider = true;
        entities.push_back(std::move(b));
        bottle_entity_ = static_cast<int>(entities.size()) - 1;

        CraftEntity c;
        c.name = "BottleCork";
        c.kind = EntityKind::Mesh;
        c.mesh = m_cork_;
        c.material = {};
        c.position = pos + math::Vec3{0.0f, 0.278f * kSpawnScale, 0.0f};
        c.scale = sc_vec;
        c.local_center = {0.0f, 0.015f, 0.0f};
        c.half_extents = {0.014f, 0.015f, 0.014f};
        c.pom_depth = 0.0f;
        c.world_lock_uv = false;
        c.casts_shadow = true;
        c.has_collider = false;
        entities.push_back(std::move(c));
        cork_entity_ = static_cast<int>(entities.size()) - 1;

        // Drinking Glass / Whiskey Tumbler next to the bottle (from Glass Bottle (10).html)
        const Vec3 cup_pos = pos + math::Vec3{0.145f * kSpawnScale, 0.0f, 0.0f};
        CraftEntity cup;
        cup.name = "GlassCup";
        cup.kind = EntityKind::Mesh;
        cup.mesh = m_cup_;
        cup.material = {};
        cup.position = cup_pos;
        cup.scale = sc_vec;
        cup.local_center = {0.0f, 0.056f, 0.0f};
        cup.half_extents = {0.045f, 0.056f, 0.045f};
        cup.pom_depth = 0.0f;
        cup.world_lock_uv = false;
        cup.casts_shadow = true;
        cup.has_collider = true;
        entities.push_back(std::move(cup));
        cup_entity_ = static_cast<int>(entities.size()) - 1;

        // Ray-traced liquid volume inside GlassCup (MAT_LIQUID = 14)
        CraftEntity cliq;
        cliq.name = "CupLiquid";
        cliq.kind = EntityKind::Mesh;
        cliq.mesh = m_cup_liquid_;
        cliq.material = {};
        cliq.position = cup_pos + math::Vec3{0.0f, 0.011f * kSpawnScale, 0.0f};
        cliq.scale = {kSpawnScale, kSpawnScale * cup_fill_, kSpawnScale};
        cliq.local_center = {0.0f, 0.048f, 0.0f};
        cliq.half_extents = {0.038f, 0.048f, 0.038f};
        cliq.pom_depth = 0.0f;
        cliq.world_lock_uv = false;
        cliq.casts_shadow = false;
        cliq.has_collider = false;
        entities.push_back(std::move(cliq));
        cup_liquid_entity_ = static_cast<int>(entities.size()) - 1;

        // Parabolic liquid pouring stream (visible while tilting & pouring into GlassCup)
        CraftEntity pstr;
        pstr.name = "PourStream";
        pstr.kind = EntityKind::Mesh;
        pstr.mesh = m_pour_stream_;
        pstr.material = {};
        pstr.position = pos + math::Vec3{0.0f, 0.29f * kSpawnScale, 0.0f};
        pstr.scale = {0.1f, 0.1f, 0.1f};
        pstr.local_center = {0.5f, -0.5f, 0.0f};
        pstr.half_extents = {0.6f, 0.6f, 0.1f};
        pstr.pom_depth = 0.0f;
        pstr.world_lock_uv = false;
        pstr.casts_shadow = false;
        pstr.has_collider = false;
        pstr.visible = false;
        entities.push_back(std::move(pstr));
        pour_stream_entity_ = static_cast<int>(entities.size()) - 1;

        for (int i = 0; i < 3; ++i) ice_entity_[static_cast<usize>(i)] = -1;
        ensure_bottle_ice(world, 2); // Start with 2 crystal ice cubes floating in the drinking glass!
        bottle_have_prev_ = false;
        selected = bottle_entity_;
        inspector_tab = InspectorTab::Object;
        right_panel_open = true;
        inspect_sky = false;
        inspect_camera = false;
        scene_dirty = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        play_spatial_ping(pos, 0.6f);
        toast("Glass Bottle + Cup + Ice added â€” use Pour Tilt, Presets & Shake in Inspector!");
        return bottle_entity_;
    }

    void ensure_bottle_ice(renderer::WorldRenderer& world, u32 n) {
        if (bottle_entity_ < 0) return;
        liquid_sim_.set_ice_count(n);
        const auto& cubes = liquid_sim_.ice();
        for (u32 i = 0; i < 3; ++i) {
            if (i < cubes.size() && ice_entity_[i] < 0) {
                CraftEntity e;
                e.name = std::format("IceCube_{}", i + 1);
                e.kind = EntityKind::Mesh;
                e.mesh = m_ice_;
                e.material = {};
                e.scale = {1, 1, 1};
                const f32 h = cubes[i].half;
                e.local_center = {0, 0, 0};
                e.half_extents = {h, h, h};
                e.pom_depth = 0.0f;
                e.world_lock_uv = false;
                e.casts_shadow = true;
                e.has_collider = false;
                entities.push_back(std::move(e));
                ice_entity_[i] = static_cast<int>(entities.size()) - 1;
            } else if (i >= cubes.size() && ice_entity_[i] >= 0 &&
                       ice_entity_[i] < static_cast<int>(entities.size())) {
                entities[static_cast<usize>(ice_entity_[i])].visible = false;
            }
            if (i < cubes.size() && ice_entity_[i] >= 0 &&
                ice_entity_[i] < static_cast<int>(entities.size())) {
                entities[static_cast<usize>(ice_entity_[i])].visible = true;
            }
        }
        world.invalidate_shadows();
    }

    static Vec3 quat_to_euler_yxz_deg(const Vec4& q) noexcept {
        // Exact conversion from unit quaternion {x,y,z,w} to CraftEntity's R = Ry * Rx * Rz (degrees)
        const f32 x = q.x, y = q.y, z = q.z, w = q.w;
        const f32 m1  = 2.0f * (x * y + w * z);
        const f32 m5  = 1.0f - 2.0f * (x * x + z * z);
        const f32 m8  = 2.0f * (x * z + w * y);
        const f32 m9  = 2.0f * (y * z - w * x);
        const f32 m10 = 1.0f - 2.0f * (x * x + y * y);
        constexpr f32 r2d = 57.29577951308232f;
        const f32 rx = std::asin(std::clamp(-m9, -1.0f, 1.0f));
        const f32 ry = std::atan2(m8, m10);
        const f32 rz = std::atan2(m1, m5);
        return {rx * r2d, ry * r2d, rz * r2d};
    }

    void clear_destructible_shards(renderer::WorldRenderer& world) {
        auto erase_sorted = [&](std::vector<int>& list) {
            if (list.empty()) return;
            std::sort(list.begin(), list.end(), std::greater<int>{});
            for (int idx : list) {
                if (idx >= 0 && idx < static_cast<int>(entities.size())) {
                    entities.erase(entities.begin() + idx);
                    auto fix = [&](int& ref) { if (ref == idx) ref = -1; else if (ref > idx) --ref; };
                    fix(bottle_entity_); fix(cork_entity_); fix(cup_entity_);
                    fix(cup_liquid_entity_); fix(pour_stream_entity_);
                    fix(destructible_entity_); fix(strike_missile_ent_);
                    fix(strike_flash_ent_); fix(strike_fireball_ent_); fix(strike_crater_ent_);
                    for (int& ie : ice_entity_) fix(ie);
                    for (int& se : strike_sections_) fix(se);
                    for (int& sm : strike_smokes_) fix(sm);
                    for (int& sh : destructible_shards_) fix(sh);
                }
            }
            list.clear();
        };
        erase_sorted(destructible_shards_);
        erase_sorted(strike_smokes_);
        auto erase_one = [&](int& ref) {
            if (ref < 0 || ref >= static_cast<int>(entities.size())) { ref = -1; return; }
            std::vector<int> tmp{ref};
            erase_sorted(tmp);
            ref = -1;
        };
        erase_one(strike_missile_ent_);
        erase_one(strike_flash_ent_);
        erase_one(strike_fireball_ent_);
        erase_one(strike_crater_ent_);
        destructible_shattered_ = false;
        strike_missile_active_ = false;
        strike_fx_age_ = -1.0f;
        strike_slowmo_timer_ = 0.0f;
        fracture_placed_.clear();
        rebuild_fracture_runtime();
        world.invalidate_shadows();
        world.invalidate_contact_ao();
    }

    int spawn_destructible_block(renderer::WorldRenderer& world, math::Vec3 /*pos*/) {
        // Load FULL District Strike Level (Desert Canyon + Asphalt Highway + 6 Multi-Story Concrete/Glass Buildings OR 14m Rock Pillar!)
        push_undo();
        clear_destructible_shards(world);
        strike_vfx_.clear();
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = true;
        clay_scene = false;
        entities.clear();
        strike_sections_.clear();
        strike_section_defs_.clear();
        bottle_entity_ = cork_entity_ = cup_entity_ = cup_liquid_entity_ = pour_stream_entity_ = -1;
        for (int& ie : ice_entity_) ie = -1;

        // Crisp desert late-afternoon sun (matches rock-strike-v25 warm canyon sun + cobalt zenith!)
        apply_sky_preset(0);
        sky.sun_hour = 15.8f;
        sky.sun_intensity = 4.4f;
        sky.sky_gain = 1.25f;
        sky.exposure = 0.72f;
        sky.fog_density = 0.00085f;

        // 1. Desert Highway & Canyon Ground
        CraftEntity gnd;
        gnd.name = "District_Highway_Terrain";
        gnd.kind = EntityKind::Mesh;
        gnd.mesh = m_highway_ground_;
        gnd.position = {0.0f, 0.0f, 0.0f};
        gnd.scale = {1, 1, 1};
        gnd.half_extents = {90.0f, 0.5f, 90.0f};
        gnd.casts_shadow = false;
        gnd.has_collider = true;
        entities.push_back(std::move(gnd));

        strike_cell_count_ = 16u;
        strike_impulse_ = 13.0f;
        destructible_ground_y_ = 0.05f;
        strike_origin_ = {0.0f, 0.05f, -13.5f};

        auto add_floor = [&](const std::string& nm, Vec3 center, Vec3 size, bool is_roof, Vec3 tint, u8 mat_id, int bld_id) {
            StrikeSectionDef def{};
            def.center_offset = center;
            def.size = size;
            def.material_id = mat_id;
            def.building_id = bld_id;
            def.shattered = false;
            strike_section_defs_.push_back(def);

            CraftEntity e;
            e.name = nm;
            e.kind = EntityKind::Mesh;
            e.mesh = world.upload(guerrilla_strike::build_building_floor_mesh(size, is_roof, tint));
            e.position = center;
            e.scale = {1, 1, 1};
            e.local_center = {0, 0, 0};
            e.half_extents = size * 0.5f;
            e.casts_shadow = true;
            e.has_collider = true;
            entities.push_back(std::move(e));
            strike_sections_.push_back(static_cast<int>(entities.size()) - 1);
        };

        if (strike_scene_mode_ == 0) {
            // 6 MULTI-STORY ARCHITECTURAL BUILDINGS FLANKING THE ASPHALT HIGHWAY!
            struct BldSpec { const char* name; f32 x; f32 z; f32 w; f32 d; int floors; Vec3 tint; };
            const BldSpec blds[] = {
                {"Tower_NorthCenter",   0.0f, -13.5f, 7.6f, 6.4f, 4, {0.72f, 0.70f, 0.66f}},
                {"Tower_NorthWest",   -13.5f, -14.2f, 6.8f, 6.2f, 3, {0.66f, 0.65f, 0.64f}},
                {"Tower_NorthEast",    14.0f, -13.8f, 7.2f, 6.0f, 5, {0.74f, 0.71f, 0.65f}},
                {"Tower_SouthCenter",   2.0f,  14.2f, 7.2f, 6.2f, 3, {0.68f, 0.67f, 0.65f}},
                {"Tower_SouthWest",   -12.5f,  13.8f, 6.4f, 5.8f, 4, {0.70f, 0.68f, 0.64f}},
                {"Tower_SouthEast",    15.5f,  14.5f, 6.6f, 6.0f, 3, {0.65f, 0.64f, 0.62f}},
            };
            constexpr f32 kFloorH = 3.2f;
            for (int bi = 0; bi < 6; ++bi) {
                const auto& B = blds[bi];
                for (int fl = 0; fl < B.floors; ++fl) {
                    const f32 cy = 0.05f + kFloorH * (static_cast<f32>(fl) + 0.5f);
                    const bool is_roof = (fl == B.floors - 1);
                    const u8 mid = (fl % 2 == 1) ? 13u : 1u;
                    add_floor(std::format("{}_F{}", B.name, fl + 1), {B.x, cy, B.z}, {B.w, kFloorH, B.d},
                              is_roof, B.tint, mid, bi);
                }
            }
            strike_origin_ = {0.0f, 0.05f, -13.5f};
        } else {
            // SCULPTED 14.4m LAYERED DESERT ROCK PILLAR MONOLITH!
            struct Tier { f32 y; f32 h; f32 rb; f32 rt; u32 sd; };
            const Tier tiers[] = {
                {2.4f, 4.8f, 3.6f, 3.1f, 11u},
                {7.2f, 4.8f, 3.1f, 2.5f, 23u},
                {11.8f, 4.4f, 2.5f, 2.0f, 37u},
            };
            for (int ti = 0; ti < 3; ++ti) {
                const auto& T = tiers[ti];
                StrikeSectionDef def{};
                def.center_offset = {0.0f, T.y, 0.0f};
                def.size = {T.rb * 1.85f, T.h, T.rb * 1.85f};
                def.material_id = 1u;
                def.building_id = 0;
                def.shattered = false;
                strike_section_defs_.push_back(def);

                CraftEntity e;
                e.name = std::format("RockPillar_Strata_{}", ti + 1);
                e.kind = EntityKind::Mesh;
                e.mesh = world.upload(guerrilla_strike::build_rock_strata_mesh(T.rb, T.rt, T.h, T.sd));
                e.position = {0.0f, T.y, 0.0f};
                e.scale = {1, 1, 1};
                e.half_extents = def.size * 0.5f;
                e.casts_shadow = true;
                e.has_collider = true;
                entities.push_back(std::move(e));
                strike_sections_.push_back(static_cast<int>(entities.size()) - 1);
            }
            strike_origin_ = {0.0f, 0.05f, 0.0f};
        }

        destructible_entity_ = strike_sections_.empty() ? -1 : strike_sections_[0];
        selected = destructible_entity_;
        inspector_tab = InspectorTab::Object;
        right_panel_open = true;
        inspect_sky = false;
        inspect_camera = false;
        scene_dirty = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        play_spatial_ping(strike_origin_, 0.7f);
        toast(strike_scene_mode_ == 0
                  ? "DISTRICT STRIKE LEVEL LOADED (6 Towers + Highway) â€” Select any tower & LAUNCH MISSILE!"
                  : "ROCK PILLAR LEVEL LOADED â€” Click LAUNCH MISSILE STRIKE!");
        return destructible_entity_;
    }

    void launch_missile_strike(renderer::WorldRenderer& world) {
        if (strike_sections_.empty()) return;
        // Aim at whichever building/floor is selected, or find the first intact building!
        int target_bld = -1;
        Vec3 target_pt = strike_origin_ + Vec3{0.0f, 3.5f, 0.0f};
        for (usize i = 0; i < strike_sections_.size() && i < strike_section_defs_.size(); ++i) {
            if (strike_sections_[i] == selected && !strike_section_defs_[i].shattered) {
                target_bld = strike_section_defs_[i].building_id;
                target_pt = strike_section_defs_[i].center_offset;
                break;
            }
        }
        if (target_bld < 0) {
            for (usize i = 0; i < strike_section_defs_.size(); ++i) {
                if (!strike_section_defs_[i].shattered) {
                    target_bld = strike_section_defs_[i].building_id;
                    target_pt = strike_section_defs_[i].center_offset;
                    break;
                }
            }
        }
        if (target_bld < 0) {
            reset_destructible(world);
            target_bld = 0;
            target_pt = strike_section_defs_.empty() ? strike_origin_ : strike_section_defs_[0].center_offset;
        }
        strike_target_bld_ = target_bld;
        strike_target_ = target_pt + Vec3{0.0f, 1.0f, (target_pt.z < 0.0f ? 2.6f : -2.6f)};
        strike_missile_start_ = strike_target_ + Vec3{-18.0f, 34.0f, 18.0f};
        strike_missile_t_ = 0.0f;
        strike_trail_accum_ = 0.0f;
        strike_missile_active_ = true;

        if (strike_missile_ent_ < 0 || strike_missile_ent_ >= static_cast<int>(entities.size())) {
            CraftEntity m;
            m.name = "TacticalMissile";
            m.kind = EntityKind::Mesh;
            m.mesh = m_missile_;
            m.position = strike_missile_start_;
            m.scale = {1.3f, 1.6f, 1.3f};
            m.casts_shadow = false;
            entities.push_back(std::move(m));
            strike_missile_ent_ = static_cast<int>(entities.size()) - 1;
        } else {
            auto& M = entities[static_cast<usize>(strike_missile_ent_)];
            M.position = strike_missile_start_;
            M.visible = true;
        }

        if (strike_flash_ent_ < 0 || strike_flash_ent_ >= static_cast<int>(entities.size())) {
            CraftEntity fl;
            fl.name = "StrikeFlashLight";
            fl.kind = EntityKind::PointLight;
            fl.light->type = renderer::LightType::Point;
            fl.position = strike_missile_start_;
            fl.light->color = {1.0f, 0.52f, 0.14f};
            fl.light->intensity = 110.0f;
            fl.light->range = 48.0f;
            fl.light->radius = 0.65f;
            fl.casts_shadow = true;
            entities.push_back(std::move(fl));
            strike_flash_ent_ = static_cast<int>(entities.size()) - 1;
        } else {
            auto& FL = entities[static_cast<usize>(strike_flash_ent_)];
            FL.position = strike_missile_start_;
            FL.light->intensity = 110.0f;
            FL.visible = true;
        }

        play_missile_whistle(strike_target_);
        toast("INCOMING TACTICAL MISSILE! Impact in 1.0s...");
    }

    void shatter_destructible(renderer::WorldRenderer& world) {
        if (strike_sections_.empty()) return;
        const auto shatter_t0 = std::chrono::steady_clock::now();
        const Vec3 impact_w = strike_target_;
        destructible_shattered_ = true;

        // Shatter all intact sections belonging to the struck building (progressive collapse!)
        for (usize si = 0; si < strike_section_defs_.size(); ++si) {
            auto& def = strike_section_defs_[si];
            if (def.shattered) continue;
            if (strike_target_bld_ >= 0 && def.building_id != strike_target_bld_) continue;
            def.shattered = true;
            if (si < strike_sections_.size() && strike_sections_[si] >= 0 &&
                strike_sections_[si] < static_cast<int>(entities.size())) {
                entities[static_cast<usize>(strike_sections_[si])].visible = false;
            }
            const auto preset = (def.material_id == 13u) ? physics::FractureMaterialPreset::Glass
                                                         : physics::FractureMaterialPreset::Concrete;
            const Vec3 he{def.size.x * 0.5f, def.size.y * 0.5f, def.size.z * 0.5f};
            const Vec3 base_pos{def.center_offset.x, def.center_offset.y - he.y, def.center_offset.z};
            // Clustered pattern centred on the actual impact (section-local; walls are axis aligned).
            const Vec3 hit_local{impact_w.x - base_pos.x, impact_w.y - base_pos.y, impact_w.z - base_pos.z};
            const Vec3 hit_clamped{std::clamp(hit_local.x, -he.x, he.x), std::clamp(hit_local.y, 0.0f, 2.0f * he.y),
                                   std::clamp(hit_local.z, -he.z, he.z)};
            (void)bake_fracture_wall_custom(world, std::format("Strike_{}", si + 1),
                                            physics::FracturePattern::Clustered, preset, he,
                                            std::clamp(strike_cell_count_, 12u, 64u),
                                            base_pos, destructible_ground_y_, false, &hit_clamped);
        }
        rebuild_rigid_body_world();
        if (fracture_bridge_) {
            // Air strike: ~90 kg TNT-equivalent per unit of strike power (Mk 82 class), Kinney-Graham blast.
            fracture_sys_.apply_explosion(impact_w, 90.0f * strike_power_);
            fracture_bridge_->update();
        }

        // Dynamic RT Flash PointLight + Ground Scorch Crater + REAL HDR Volumetric Fireball/Smoke/Shockwave Dust!
        if (strike_flash_ent_ < 0 || strike_flash_ent_ >= static_cast<int>(entities.size())) {
            CraftEntity fl;
            fl.name = "StrikeFlashLight";
            fl.kind = EntityKind::PointLight;
            fl.light->type = renderer::LightType::Point;
            fl.position = impact_w;
            fl.light->color = {1.0f, 0.56f, 0.16f};
            fl.light->intensity = 920.0f * strike_power_;
            fl.light->range = 56.0f;
            fl.light->radius = 1.4f;
            fl.casts_shadow = true;
            entities.push_back(std::move(fl));
            strike_flash_ent_ = static_cast<int>(entities.size()) - 1;
        } else {
            auto& FL = entities[static_cast<usize>(strike_flash_ent_)];
            FL.position = impact_w;
            FL.light->intensity = 920.0f * strike_power_;
            FL.light->range = 56.0f;
            FL.light->radius = 1.4f;
            FL.visible = true;
        }

        CraftEntity cr;
        cr.name = "BlastCrater";
        cr.kind = EntityKind::Mesh;
        cr.mesh = m_crater_;
        cr.position = {impact_w.x, destructible_ground_y_ + 0.02f, impact_w.z};
        cr.scale = {5.2f * strike_power_, 1.0f, 5.2f * strike_power_};
        cr.casts_shadow = false;
        entities.push_back(std::move(cr));
        strike_crater_ent_ = static_cast<int>(entities.size()) - 1;

        const bool from_raid = strike_from_raid_;
        strike_from_raid_ = false;
        if (!from_raid) {
            // Spawn 49 HDR volumetric fireballs, rising dark FBM smoke plumes, and expanding shockwave dust rings!
            strike_vfx_.spawn_detonation(impact_w, strike_power_, destructible_ground_y_);
            // ExplosionSystem sparks/embers/debris + the physically delayed boom (its audio cue plays the sound).
            (void)explosion_sys_.detonate(explosion_preset_, impact_w,
                                          static_cast<std::uint64_t>(0xE7710510ull + destructible_shards_.size()));
            strike_slowmo_timer_ = strike_slowmo_ ? 1.25f : 0.0f; // one slow-mo per missile, not per raid bomb
        }

        strike_fx_age_ = 0.0f;
        strike_shake_trauma_ = strike_shake_ ? 1.0f : 0.0f;
        scene_dirty = true;
        world.invalidate_shadows();
        world.invalidate_contact_ao();

        // Boom + debris cascade come from the ExplosionSystem audio cue (delayed by distance / 343 m/s), so the
        // sound is in sync with the flash instead of playing twice (instant + delayed).
        NOVA_INFO("Strike", "shatter building {} in {:.1f} ms", strike_target_bld_,
                  std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - shatter_t0).count());
        toast(std::format("DIRECT HIT! {} Voronoi shards + HDR Volumetric Fire/Smoke!", destructible_shards_.size()));
    }

    // World query for ExplosionSystem particles: sparks / embers / debris bounce off static colliders (buildings, props).
    static bool explosion_ray_thunk(void* user, const Vec3& o, const Vec3& d, f32 max_dist, Vec3& point, Vec3& normal) {
        const auto* self = static_cast<const Studio*>(user);
        if (self->rigid_world_.bodies().empty()) return false;
        const auto hit = self->rigid_world_.raycast(o, d, max_dist, physics::kLayerStatic, true);
        if (!hit) return false;
        point = hit->point;
        normal = hit->normal;
        return true;
    }

    void explode_destructible(renderer::WorldRenderer& world) {
        if (!destructible_shattered_) {
            shatter_destructible(world);
            return;
        }
        const Vec3 origin = strike_origin_ + Vec3{0.0f, 1.2f, 0.0f};
        if (fracture_bridge_) {
            fracture_sys_.apply_explosion(origin, 90.0f * strike_power_);
            fracture_bridge_->update();
        }
        strike_fx_age_ = 0.0f;
        strike_shake_trauma_ = strike_shake_ ? 0.85f : 0.0f;
        play_explosion_boom(origin, strike_power_);
        play_debris_cascade(origin);
        toast("Secondary blast wave detonated!");
    }

    void reset_destructible(renderer::WorldRenderer& world) {
        clear_destructible_shards(world);
        strike_vfx_.clear();
        explosion_sys_.reset();
        delayed_booms_.clear();
        for (auto& def : strike_section_defs_) def.shattered = false;
        for (int idx : strike_sections_) {
            if (idx >= 0 && idx < static_cast<int>(entities.size())) {
                entities[static_cast<usize>(idx)].visible = true;
            }
        }
        if (!strike_sections_.empty()) {
            destructible_entity_ = strike_sections_[0];
            selected = destructible_entity_;
        }
        scene_dirty = true;
        toast("District structures restored intact!");
    }

    int spawn_water(renderer::WorldRenderer& world, Vec3 pos = {0.0f, 0.05f, -6.0f}) {
        push_undo();
        if (water_settings.wave_height < 0.05f) {
            water_settings.wave_height = 0.28f;
        }
        CraftEntity e;
        e.name = std::format("Water_Waves_{:02d}", static_cast<int>(entities.size()) + 1);
        e.kind = EntityKind::Water;
        renderer::MeshData wm = renderer::make_water_mesh(28.0f, 28.0f, 96, 96, 0.0f);
        for (auto& v : wm.vertices) {
            v.color.x = 1.0f; // enables mainVS GPU Gerstner wave displacement!
        }
        e.mesh = world.upload(wm);
        e.casts_shadow = false; // allows real-time sunlight & Snell RT refraction straight through spawned AAA water!
        e.material = {}; // procedural MAT_WATER + Gerstner waves + foam in world.slang!
        e.position = pos;
        e.scale = {1.0f, 1.0f, 1.0f};
        e.local_center = {0.0f, 0.0f, 0.0f};
        e.half_extents = {14.0f, 0.45f, 14.0f};
        e.casts_shadow = false;
        e.has_collider = false;
        entities.push_back(std::move(e));
        selected = static_cast<int>(entities.size()) - 1;
        inspect_sky = false;
        scene_dirty = true;
        play_spatial_ping(pos, 0.7f);
        toast("Added Gerstner Water Surface (adjust waves & foam in Inspector!)");
        return selected;
    }

    void sync_cloth_wind_from_angles() {
        const f32 yaw = math::radians(cloth_wind_yaw_deg_);
        const f32 pitch = math::radians(cloth_wind_pitch_deg_);
        const f32 cp = std::cos(pitch);
        cloth_cfg.wind = {std::cos(yaw) * cp, std::sin(pitch), std::sin(yaw) * cp};
        cloth_sim_.set_wind_params(cloth_cfg.wind, cloth_cfg.wind_strength, cloth_cfg.wind_turbulence);
    }

    // Procedural Seamless 512x512 PBR Woven Fabric Material Generator (Albedo + Normal + ORM + AO)
    renderer::MaterialId build_cloth_pbr_material(renderer::WorldRenderer& world, u8 fabric_type, u8 color_idx) {
        constexpr u32 kSize = 512u;
        constexpr f32 kPi = 3.14159265359f;

        static constexpr Vec3 kSwatches[5] = {
            {0.93f, 0.94f, 0.96f}, // 0: Pearl Silk
            {0.34f, 0.60f, 0.92f}, // 1: Azure Silk
            {0.76f, 0.16f, 0.21f}, // 2: Royal Crimson
            {0.88f, 0.74f, 0.46f}, // 3: Champagne Gold
            {0.21f, 0.24f, 0.29f}, // 4: Graphite
        };
        const Vec3 base_tint = kSwatches[std::min<u8>(color_idx, 4u)];

        auto hash2 = [](u32 x, u32 y) -> f32 {
            u32 h = x * 374761393u + y * 668265263u;
            h = (h ^ (h >> 13u)) * 1274126177u;
            return static_cast<f32>(h ^ (h >> 16u)) / 4294967295.0f;
        };

        std::vector<f32> height(static_cast<usize>(kSize) * kSize, 0.5f);
        std::vector<f32> rough_map(static_cast<usize>(kSize) * kSize, 0.5f);
        std::vector<f32> ao_map(static_cast<usize>(kSize) * kSize, 1.0f);
        std::vector<Vec3> alb_map(static_cast<usize>(kSize) * kSize, base_tint);

        const f32 threads = (fabric_type == 0) ? 72.0f   // Silk: ultra-fine satin threads
                          : (fabric_type == 1) ? 44.0f   // Linen: crisp organic basket weave
                          : (fabric_type == 2) ? 96.0f   // Velvet: dense plush micro-pile
                          : (fabric_type == 3) ? 56.0f   // Denim: 2x2 diagonal twill
                          : 64.0f;                       // Tech Ripstop: precision grid

        for (u32 y = 0; y < kSize; ++y) {
            for (u32 x = 0; x < kSize; ++x) {
                const f32 u = static_cast<f32>(x) / static_cast<f32>(kSize);
                const f32 v = static_cast<f32>(y) / static_cast<f32>(kSize);
                const f32 ux = u * threads;
                const f32 vy = v * threads;
                const u32 tx = static_cast<u32>(ux);
                const u32 ty = static_cast<u32>(vy);
                const f32 fx = ux - std::floor(ux);
                const f32 fy = vy - std::floor(vy);

                // Cylindrical yarn cross-section (0 at gap, 1 at yarn crest)
                const f32 arch_x = std::sin(fx * kPi);
                const f32 arch_y = std::sin(fy * kPi);
                const f32 slub_x = 0.90f + 0.20f * hash2(tx & 63u, 17u);
                const f32 slub_y = 0.90f + 0.20f * hash2(31u, ty & 63u);
                const f32 micro  = hash2(x, y);

                f32 h = 0.5f;
                f32 r = 0.5f;
                f32 ao = 1.0f;
                Vec3 col = base_tint;

                if (fabric_type == 0) {
                    // SILK SATIN: 4-harness satin float weave (luminous directional sheen)
                    const bool warp_top = ((tx + ty * 2u) & 3u) != 0u;
                    const f32 w_h = (0.35f + 0.65f * arch_x) * (0.85f + 0.15f * std::sin(fy * kPi));
                    const f32 f_h = (0.30f + 0.60f * arch_y) * (0.85f + 0.15f * std::sin(fx * kPi));
                    h = warp_top ? (0.48f + 0.46f * w_h) : (0.28f + 0.42f * f_h);
                    h += (micro - 0.5f) * 0.03f;
                    r = warp_top ? (0.25f + 0.09f * (1.0f - arch_x)) : (0.35f + 0.10f * (1.0f - arch_y));
                    ao = 0.80f + 0.20f * h;
                    const f32 luster = warp_top ? (1.02f + 0.04f * arch_x) : 0.95f;
                    col = base_tint * luster;
                } else if (fabric_type == 1) {
                    // LINEN: 1x1 plain basket weave with natural slub yarn variation
                    const bool warp_top = ((tx + ty) & 1u) == 0u;
                    const f32 w_h = arch_x * (0.55f + 0.45f * std::sin(fy * kPi)) * slub_x;
                    const f32 f_h = arch_y * (0.55f + 0.45f * std::sin(fx * kPi)) * slub_y;
                    h = warp_top ? (0.35f + 0.62f * w_h) : (0.30f + 0.58f * f_h);
                    h += (micro - 0.5f) * 0.06f;
                    r = 0.72f + 0.14f * (1.0f - std::clamp(h, 0.0f, 1.0f));
                    ao = 0.68f + 0.32f * std::clamp(h, 0.0f, 1.0f);
                    const f32 yarn_var = warp_top ? (0.96f + 0.08f * slub_x) : (0.91f + 0.08f * slub_y);
                    col = base_tint * yarn_var;
                } else if (fabric_type == 2) {
                    // ROYAL VELVET: fine dense isotropic micro-pile with plush depth
                    const f32 pile = 0.5f + 0.35f * arch_x * arch_y + 0.28f * (micro - 0.5f);
                    h = std::clamp(pile, 0.05f, 1.0f);
                    r = 0.56f + 0.18f * micro;
                    ao = 0.72f + 0.28f * h;
                    col = base_tint * (0.86f + 0.18f * h);
                } else if (fabric_type == 3) {
                    // DENIM TWILL: classic 2x2 diagonal twill (45-deg ridges, dyed warp + pale weft)
                    const bool warp_top = ((tx + ty) & 3u) < 2u;
                    const f32 w_h = arch_x * (0.65f + 0.35f * std::sin(fy * kPi)) * slub_x;
                    const f32 f_h = arch_y * (0.65f + 0.35f * std::sin(fx * kPi)) * slub_y;
                    h = warp_top ? (0.42f + 0.55f * w_h) : (0.24f + 0.48f * f_h);
                    h += (micro - 0.5f) * 0.05f;
                    r = 0.76f + 0.14f * (1.0f - std::clamp(h, 0.0f, 1.0f));
                    ao = 0.66f + 0.34f * std::clamp(h, 0.0f, 1.0f);
                    const Vec3 weft_col = base_tint * 0.65f + Vec3{0.28f, 0.29f, 0.31f};
                    col = warp_top ? (base_tint * (0.94f + 0.10f * slub_x)) : weft_col;
                } else {
                    // TECH RIPSTOP: crisp micro-weave + raised reinforcement grid every 8 threads
                    const bool rip_x = (tx & 7u) == 0u;
                    const bool rip_y = (ty & 7u) == 0u;
                    const bool warp_top = ((tx + ty) & 1u) == 0u;
                    f32 base_h = warp_top ? (0.38f + 0.40f * arch_x) : (0.34f + 0.38f * arch_y);
                    if (rip_x || rip_y) base_h = std::min(1.0f, base_h + 0.28f * (rip_x ? arch_x : arch_y));
                    h = base_h + (micro - 0.5f) * 0.025f;
                    r = (rip_x || rip_y) ? 0.30f : (0.42f + 0.08f * (1.0f - base_h));
                    ao = 0.78f + 0.22f * std::clamp(h, 0.0f, 1.0f);
                    col = base_tint * ((rip_x || rip_y) ? 1.06f : 0.96f);
                }

                const usize idx = static_cast<usize>(y) * kSize + x;
                height[idx] = std::clamp(h, 0.0f, 1.0f);
                rough_map[idx] = std::clamp(r, 0.08f, 0.98f);
                ao_map[idx] = std::clamp(ao, 0.35f, 1.0f);
                alb_map[idx] = {std::clamp(col.x, 0.0f, 1.0f),
                                std::clamp(col.y, 0.0f, 1.0f),
                                std::clamp(col.z, 0.0f, 1.0f)};
            }
        }

        renderer::ImageData img_alb{kSize, kSize, std::vector<u8>(static_cast<usize>(kSize) * kSize * 4u)};
        renderer::ImageData img_nrm{kSize, kSize, std::vector<u8>(static_cast<usize>(kSize) * kSize * 4u)};
        renderer::ImageData img_orm{kSize, kSize, std::vector<u8>(static_cast<usize>(kSize) * kSize * 4u)};
        renderer::ImageData img_ao {kSize, kSize, std::vector<u8>(static_cast<usize>(kSize) * kSize * 4u)};

        const f32 bump_strength = (fabric_type == 0) ? 2.4f
                                : (fabric_type == 1) ? 4.2f
                                : (fabric_type == 2) ? 3.2f
                                : (fabric_type == 3) ? 4.8f
                                : 3.4f;

        auto to_u8 = [](f32 v) -> u8 {
            return static_cast<u8>(std::clamp(std::round(v * 255.0f), 0.0f, 255.0f));
        };

        for (u32 y = 0; y < kSize; ++y) {
            const u32 ym = (y + kSize - 1u) & (kSize - 1u);
            const u32 yp = (y + 1u) & (kSize - 1u);
            for (u32 x = 0; x < kSize; ++x) {
                const u32 xm = (x + kSize - 1u) & (kSize - 1u);
                const u32 xp = (x + 1u) & (kSize - 1u);
                const usize idx = static_cast<usize>(y) * kSize + x;
                const usize px = idx * 4u;

                // Seamless central-difference tangent-space normal
                const f32 dx = (height[static_cast<usize>(y) * kSize + xp] - height[static_cast<usize>(y) * kSize + xm]) * bump_strength;
                const f32 dy = (height[static_cast<usize>(yp) * kSize + x] - height[static_cast<usize>(ym) * kSize + x]) * bump_strength;
                const Vec3 n = math::normalize(Vec3{-dx, -dy, 1.0f});

                img_alb.rgba[px + 0] = to_u8(alb_map[idx].x);
                img_alb.rgba[px + 1] = to_u8(alb_map[idx].y);
                img_alb.rgba[px + 2] = to_u8(alb_map[idx].z);
                img_alb.rgba[px + 3] = 255u;

                img_nrm.rgba[px + 0] = to_u8(n.x * 0.5f + 0.5f);
                img_nrm.rgba[px + 1] = to_u8(n.y * 0.5f + 0.5f);
                img_nrm.rgba[px + 2] = to_u8(n.z * 0.5f + 0.5f);
                img_nrm.rgba[px + 3] = 255u;

                // glTF ORM: R = AO, G = Roughness, B = Metallic (0 for dielectric fabric)
                const u8 ao_b = to_u8(ao_map[idx]);
                img_orm.rgba[px + 0] = ao_b;
                img_orm.rgba[px + 1] = to_u8(rough_map[idx]);
                img_orm.rgba[px + 2] = 0u;
                img_orm.rgba[px + 3] = 255u;

                img_ao.rgba[px + 0] = ao_b;
                img_ao.rgba[px + 1] = ao_b;
                img_ao.rgba[px + 2] = ao_b;
                img_ao.rgba[px + 3] = 255u;
            }
        }

        // Safely retire previous cloth textures after frames-in-flight
        world.retire_texture(cloth_tex_alb_);
        world.retire_texture(cloth_tex_nrm_);
        world.retire_texture(cloth_tex_orm_);
        world.retire_texture(cloth_tex_ao_);

        cloth_tex_alb_ = world.upload_texture(img_alb, true, false);
        cloth_tex_nrm_ = world.upload_texture(img_nrm, false, true);
        cloth_tex_orm_ = world.upload_texture(img_orm, false, false);
        cloth_tex_ao_  = world.upload_texture(img_ao,  false, false);

        renderer::PbrMaterial pm{};
        pm.base_color = cloth_tex_alb_;
        pm.normal = cloth_tex_nrm_;
        pm.metallic_roughness = cloth_tex_orm_;
        pm.occlusion = cloth_tex_ao_;
        pm.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f};
        pm.metallic = 1.0f;
        pm.roughness = 1.0f;
        pm.double_sided = true;
        pm.occlusion_strength = 0.78f;
        pm.normal_scale = (fabric_type == 0) ? 0.85f
                        : (fabric_type == 1) ? 1.25f
                        : (fabric_type == 2) ? 1.05f
                        : (fabric_type == 3) ? 1.35f
                        : 1.00f;
        if (fabric_type == 0) {
            pm.clearcoat_factor = 0.24f;
            pm.clearcoat_roughness = 0.24f;
        } else if (fabric_type == 2) {
            pm.clearcoat_factor = 0.14f;
            pm.clearcoat_roughness = 0.46f;
        } else if (fabric_type == 4) {
            pm.clearcoat_factor = 0.18f;
            pm.clearcoat_roughness = 0.28f;
        }
        return world.add_material(pm);
    }

    // Smart Fabric Calibration: couples XPBD physics + PBR woven fabric material together!
    void apply_cloth_fabric_preset(renderer::WorldRenderer& world, CraftEntity& e, u8 fabric_type, bool apply_physics = true) {
        cloth_fabric_type_ = std::min<u8>(fabric_type, 4u);
        if (apply_physics) {
            switch (cloth_fabric_type_) {
                case 0: // Silk Satin — crisp inextensible thread, whisper-soft dihedral curvature
                    cloth_cfg.mass = 0.62f; cloth_cfg.stiffness = 0.98f; cloth_cfg.bending = 0.22f;
                    cloth_cfg.damping = 0.011f; cloth_cfg.air_drag = 0.85f; cloth_cfg.wind_turbulence = 0.95f;
                    cloth_cfg.pin_slack = 0.025f; cloth_cfg.gravity.y = -7.2f;
                    cloth_cfg.friction = 0.22f;
                    cloth_cfg.strain_limiting = true; cloth_cfg.max_edge_strain = 0.025f; cloth_cfg.stretch_damping = 0.24f;
                    break;
                case 1: // Natural Linen — crisp woven structure, regular vertical pleats
                    cloth_cfg.mass = 1.15f; cloth_cfg.stiffness = 0.995f; cloth_cfg.bending = 0.48f;
                    cloth_cfg.damping = 0.018f; cloth_cfg.air_drag = 0.60f; cloth_cfg.wind_turbulence = 0.68f;
                    cloth_cfg.pin_slack = 0.020f; cloth_cfg.gravity.y = -9.8f;
                    cloth_cfg.friction = 0.48f;
                    cloth_cfg.strain_limiting = true; cloth_cfg.max_edge_strain = 0.015f; cloth_cfg.stretch_damping = 0.32f;
                    break;
                case 2: // Royal Velvet — plush heavy drape, broad soft folds
                    cloth_cfg.mass = 1.65f; cloth_cfg.stiffness = 0.99f; cloth_cfg.bending = 0.56f;
                    cloth_cfg.damping = 0.026f; cloth_cfg.air_drag = 0.52f; cloth_cfg.wind_turbulence = 0.55f;
                    cloth_cfg.pin_slack = 0.024f; cloth_cfg.gravity.y = -10.5f;
                    cloth_cfg.friction = 0.72f;
                    cloth_cfg.strain_limiting = true; cloth_cfg.max_edge_strain = 0.020f; cloth_cfg.stretch_damping = 0.36f;
                    break;
                case 3: // Denim Twill — architectural taut canvas, broad stiff folds
                    cloth_cfg.mass = 2.35f; cloth_cfg.stiffness = 1.00f; cloth_cfg.bending = 0.78f;
                    cloth_cfg.damping = 0.032f; cloth_cfg.air_drag = 0.42f; cloth_cfg.wind_turbulence = 0.42f;
                    cloth_cfg.pin_slack = 0.015f; cloth_cfg.gravity.y = -11.5f;
                    cloth_cfg.friction = 0.58f;
                    cloth_cfg.strain_limiting = true; cloth_cfg.max_edge_strain = 0.010f; cloth_cfg.stretch_damping = 0.44f;
                    break;
                default: // Tech Ripstop — razor-taut parachute sailcloth
                    cloth_cfg.mass = 0.50f; cloth_cfg.stiffness = 1.00f; cloth_cfg.bending = 0.34f;
                    cloth_cfg.damping = 0.010f; cloth_cfg.air_drag = 0.96f; cloth_cfg.wind_turbulence = 1.15f;
                    cloth_cfg.pin_slack = 0.018f; cloth_cfg.gravity.y = -6.0f;
                    cloth_cfg.friction = 0.30f;
                    cloth_cfg.strain_limiting = true; cloth_cfg.max_edge_strain = 0.012f; cloth_cfg.stretch_damping = 0.30f;
                    break;
            }
            cloth_sim_.set_physics_params(cloth_cfg.mass, cloth_cfg.stiffness, cloth_cfg.bending,
                                          cloth_cfg.damping, cloth_cfg.gravity);
            cloth_sim_.set_pin_slack(cloth_cfg.pin_slack);
            cloth_sim_.set_friction(cloth_cfg.friction);
            cloth_sim_.set_strain_limiting(cloth_cfg.strain_limiting, cloth_cfg.max_edge_strain, cloth_cfg.stretch_damping);
            sync_cloth_wind_from_angles();
        }
        e.material = build_cloth_pbr_material(world, cloth_fabric_type_, cloth_color_idx_);
        e.uv_tile = {cloth_uv_tile_, cloth_uv_tile_};
    }

    void sync_cloth_mesh(renderer::WorldRenderer& world, CraftEntity& e) {
        const auto& pos = cloth_sim_.positions();
        const auto& nrm = cloth_sim_.normals();
        const auto& tan = cloth_sim_.tangents();
        const auto& fao = cloth_sim_.fold_ao();
        const u32 cols = std::max(1u, cloth_sim_.config().columns);
        const u32 rows = std::max(1u, cloth_sim_.config().rows);
        cloth_verts_.resize(pos.size());
        const Vec3 fallback_n = cloth_cfg.horizontal ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
        for (usize i = 0; i < pos.size(); ++i) {
            const u32 c = static_cast<u32>(i) % cols;
            const u32 r = static_cast<u32>(i) / cols;
            const f32 u = static_cast<f32>(c) / static_cast<f32>(std::max(1u, cols - 1u));
            const f32 v = static_cast<f32>(r) / static_cast<f32>(std::max(1u, rows - 1u));
            const f32 ao = (i < fao.size()) ? fao[i] : 1.0f;
            const Vec4 col{ao, ao, ao, 0.0f};
            const Vec4 t = (i < tan.size()) ? tan[i] : Vec4{1.0f, 0.0f, 0.0f, 1.0f};
            cloth_verts_[i] = {pos[i], i < nrm.size() ? nrm[i] : fallback_n, col, {u, v}, t};
        }
        if (e.mesh.id != 0) {
            world.update_vertices(e.mesh, cloth_verts_);
        }
    }

    void cloth_swap_globals(ClothSlot& slot) noexcept {
        std::swap(cloth_cfg, slot.cfg);
        std::swap(cloth_sim_, slot.sim);
        std::swap(cloth_verts_, slot.verts);
        std::swap(cloth_fabric_type_, slot.fabric);
        std::swap(cloth_color_idx_, slot.color);
        std::swap(cloth_grid_res_, slot.grid);
        std::swap(cloth_uv_tile_, slot.uv_tile);
        std::swap(cloth_tex_alb_, slot.alb);
        std::swap(cloth_tex_nrm_, slot.nrm);
        std::swap(cloth_tex_orm_, slot.orm);
        std::swap(cloth_tex_ao_, slot.ao);
        std::swap(cloth_wind_yaw_deg_, slot.yaw);
        std::swap(cloth_wind_pitch_deg_, slot.pitch);
        std::swap(cloth_sync_scene_wind_, slot.sync_scene_wind);
    }

    // Park the active cloth's state in its slot; the cloth_* members are then free for a new cloth.
    void park_active_cloth() noexcept {
        if (cloth_active_guid_ != 0u) cloth_swap_globals(cloth_slots_[cloth_active_guid_]);
        cloth_active_guid_ = 0u;
    }

    // Copies the active cloth's live settings onto CraftEntity::cloth for .nscene persistence.
    void sync_cloth_props_to_entity(CraftEntity& e) const noexcept {
        auto& cp = e.cloth.get();
        cp.saved = true;
        cp.fabric_type = cloth_fabric_type_;
        cp.color_idx = cloth_color_idx_;
        cp.grid_res = cloth_grid_res_;
        cp.pin_mode = static_cast<u8>(cloth_cfg.pin_mode);
        cp.horizontal = cloth_cfg.horizontal;
        cp.uv_tile = cloth_uv_tile_;
        cp.mass = cloth_cfg.mass;
        cp.stiffness = cloth_cfg.stiffness;
        cp.bending = cloth_cfg.bending;
        cp.damping = cloth_cfg.damping;
        cp.pin_slack = cloth_cfg.pin_slack;
        cp.gravity_y = cloth_cfg.gravity.y;
        cp.wind_strength = cloth_cfg.wind_strength;
        cp.wind_turbulence = cloth_cfg.wind_turbulence;
        cp.wind_yaw_deg = cloth_wind_yaw_deg_;
        cp.wind_pitch_deg = cloth_wind_pitch_deg_;
        cp.sync_scene_wind = cloth_sync_scene_wind_;
        cp.self_collision = cloth_cfg.self_collision;
        cp.strain_limiting = cloth_cfg.strain_limiting;
        cp.tethers = cloth_cfg.tethers;
        cp.friction = cloth_cfg.friction;
    }

    // Restores a saved Cloth entity's fabric, color, pins, wind & XPBD physics from e.cloth.
    void apply_cloth_props_from_entity(renderer::WorldRenderer& world, CraftEntity& e) {
        if (e.kind != EntityKind::Cloth || !e.cloth->saved) return;
        bind_cloth(world, e);
        const auto& cp = e.cloth.get();
        cloth_fabric_type_ = static_cast<u8>(std::min<u32>(cp.fabric_type, 4u));
        cloth_color_idx_ = static_cast<u8>(std::min<u32>(cp.color_idx, 4u));
        cloth_grid_res_ = std::clamp(cp.grid_res, 16u, 72u);
        cloth_uv_tile_ = std::clamp(cp.uv_tile, 0.5f, 32.0f);
        cloth_cfg.pin_mode = static_cast<physics::ClothPinMode>(std::min<u32>(cp.pin_mode, 4u));
        cloth_cfg.horizontal = cp.horizontal;
        cloth_cfg.origin = cp.horizontal ? Vec3{0.0f, 0.0f, 0.0f} : Vec3{-1.60f, 1.60f, 0.0f};
        cloth_cfg.mass = std::clamp(cp.mass, 0.1f, 20.0f);
        cloth_cfg.stiffness = std::clamp(cp.stiffness, 0.05f, 1.0f);
        cloth_cfg.bending = std::clamp(cp.bending, 0.0f, 1.0f);
        cloth_cfg.damping = std::clamp(cp.damping, 0.001f, 0.5f);
        cloth_cfg.pin_slack = std::clamp(cp.pin_slack, -0.15f, 0.30f);
        cloth_cfg.gravity = {0.0f, std::clamp(cp.gravity_y, -30.0f, 15.0f), 0.0f};
        cloth_cfg.wind_strength = std::clamp(cp.wind_strength, 0.0f, 30.0f);
        cloth_cfg.wind_turbulence = std::clamp(cp.wind_turbulence, 0.0f, 6.0f);
        cloth_wind_yaw_deg_ = cp.wind_yaw_deg;
        cloth_wind_pitch_deg_ = cp.wind_pitch_deg;
        cloth_sync_scene_wind_ = cp.sync_scene_wind;
        cloth_cfg.self_collision = cp.self_collision;
        cloth_cfg.strain_limiting = cp.strain_limiting;
        cloth_cfg.tethers = cp.tethers;
        cloth_cfg.friction = std::clamp(cp.friction, 0.0f, 1.0f);
        e.material = build_cloth_pbr_material(world, cloth_fabric_type_, cloth_color_idx_);
        rebuild_cloth_mesh(world, e);
        cloth_sim_.set_self_collision(cloth_cfg.self_collision);
        cloth_sim_.set_strain_limiting(cloth_cfg.strain_limiting, cloth_cfg.max_edge_strain, cloth_cfg.stretch_damping);
        cloth_sim_.set_tethers(cloth_cfg.tethers, cloth_cfg.tether_slack);
        cloth_sim_.set_friction(cloth_cfg.friction);
    }

    // Safely releases GPU cloth binding, PBR textures, and slot state when a Cloth entity is deleted.
    void cleanup_deleted_cloth(u64 guid, renderer::WorldRenderer& world) {
        if (guid == 0u) return;
        if (cloth_gpu_guid_ == guid) {
            world.cloth_gpu_unbind();
            cloth_gpu_guid_ = 0u;
            cloth_gpu_rebind_ = true;
        }
        if (cloth_active_guid_ == guid) {
            world.retire_texture(cloth_tex_alb_);
            world.retire_texture(cloth_tex_nrm_);
            world.retire_texture(cloth_tex_orm_);
            world.retire_texture(cloth_tex_ao_);
            cloth_tex_alb_ = {}; cloth_tex_nrm_ = {}; cloth_tex_orm_ = {}; cloth_tex_ao_ = {};
            cloth_active_guid_ = 0u;
        }
        if (const auto it = cloth_slots_.find(guid); it != cloth_slots_.end()) {
            world.retire_texture(it->second.alb);
            world.retire_texture(it->second.nrm);
            world.retire_texture(it->second.orm);
            world.retire_texture(it->second.ao);
            cloth_slots_.erase(it);
        }
        cloth_prev_model_.erase(guid);
    }

    // Clears all cloth solver slots & unbinds GPU cloth when switching/resetting scenes.
    void clear_all_cloth_slots(renderer::WorldRenderer& world) {
        if (cloth_gpu_guid_ != 0u || world.cloth_gpu_active()) {
            world.cloth_gpu_unbind();
            cloth_gpu_guid_ = 0u;
            cloth_gpu_rebind_ = true;
        }
        world.retire_texture(cloth_tex_alb_);
        world.retire_texture(cloth_tex_nrm_);
        world.retire_texture(cloth_tex_orm_);
        world.retire_texture(cloth_tex_ao_);
        cloth_tex_alb_ = {}; cloth_tex_nrm_ = {}; cloth_tex_orm_ = {}; cloth_tex_ao_ = {};
        for (auto& [g, sl] : cloth_slots_) {
            (void)g;
            world.retire_texture(sl.alb);
            world.retire_texture(sl.nrm);
            world.retire_texture(sl.orm);
            world.retire_texture(sl.ao);
        }
        cloth_slots_.clear();
        cloth_prev_model_.clear();
        cloth_active_guid_ = 0u;
    }

    // Make entity e the active cloth (cloth_* members = its state). Each cloth keeps its own
    // simulation, fabric, wind and textures, so several cloths no longer share (and N-times step)
    // one global solver.
    void bind_cloth(renderer::WorldRenderer& world, CraftEntity& e) {
        const u64 guid = ensure_entity_guid(e);
        if (guid == cloth_active_guid_) return;
        if (cloth_active_guid_ == 0u && cloth_slots_.find(guid) == cloth_slots_.end()) {
            cloth_active_guid_ = guid; // first cloth seen: it owns the current state
            return;
        }
        const bool fresh = cloth_slots_.find(guid) == cloth_slots_.end();
        if (fresh) {
            // Unknown cloth (duplicated / loaded): start from the active cloth's settings with its own
            // textures and its own dynamic mesh (a duplicate would otherwise share the source's buffer).
            ClothSlot s;
            s.cfg = cloth_cfg;
            s.sim = cloth_sim_;
            s.fabric = cloth_fabric_type_;
            s.color = cloth_color_idx_;
            s.grid = cloth_grid_res_;
            s.uv_tile = cloth_uv_tile_;
            s.yaw = cloth_wind_yaw_deg_;
            s.pitch = cloth_wind_pitch_deg_;
            s.sync_scene_wind = cloth_sync_scene_wind_;
            cloth_slots_.emplace(guid, std::move(s));
        }
        park_active_cloth();
        cloth_swap_globals(cloth_slots_[guid]);
        cloth_active_guid_ = guid;
        if (fresh) {
            rebuild_cloth_mesh(world, e);
            e.material = build_cloth_pbr_material(world, cloth_fabric_type_, cloth_color_idx_);
        }
    }

    void rebuild_cloth_mesh(renderer::WorldRenderer& world, CraftEntity& e) {
        cloth_gpu_rebind_ = true; // GPU cloth restarts from the rebuilt rest state
        cloth_reset_pending_ = true;
        constexpr f32 kPhysicalSpan = 3.20f;
        cloth_cfg.columns = std::clamp(cloth_grid_res_, 16u, 72u);
        cloth_cfg.rows = std::clamp(cloth_grid_res_, 16u, 72u);
        cloth_cfg.spacing = kPhysicalSpan / static_cast<f32>(std::max(1u, cloth_cfg.columns - 1u));
        cloth_sim_.reset(cloth_cfg);
        sync_cloth_wind_from_angles();
        cloth_sim_.set_physics_params(cloth_cfg.mass, cloth_cfg.stiffness, cloth_cfg.bending,
                                      cloth_cfg.damping, cloth_cfg.gravity);
        cloth_sim_.set_pin_slack(cloth_cfg.pin_slack);
        renderer::MeshData md;
        sync_cloth_mesh(world, e);
        md.vertices = cloth_verts_;
        md.indices = cloth_sim_.indices();
        e.mesh = world.upload_dynamic(md);
        e.uv_tile = {cloth_uv_tile_, cloth_uv_tile_};
        const f32 span_x = 0.5f * static_cast<f32>(cloth_cfg.columns - 1u) * cloth_cfg.spacing;
        const f32 span_y = 0.5f * static_cast<f32>(cloth_cfg.rows - 1u) * cloth_cfg.spacing;
        e.half_extents = cloth_cfg.horizontal ? Vec3{span_x, 0.55f, span_y} : Vec3{span_x, span_y, 0.55f};
        sync_cloth_props_to_entity(e);
    }

    int spawn_cloth(renderer::WorldRenderer& world, Vec3 pos = {0.0f, 2.2f, -4.0f}) {
        push_undo();
        park_active_cloth(); // keep the previous cloth's sim / fabric / textures intact
        cloth_grid_res_ = 44;
        cloth_uv_tile_ = 5.0f;
        cloth_fabric_type_ = 0; // Silk Satin
        cloth_color_idx_ = 0;   // Pearl White
        cloth_cfg = {};
        cloth_cfg.columns = cloth_grid_res_;
        cloth_cfg.rows = cloth_grid_res_;
        cloth_cfg.spacing = 3.20f / static_cast<f32>(cloth_grid_res_ - 1u);
        cloth_cfg.origin = {0.0f, 0.0f, 0.0f};
        cloth_cfg.horizontal = true;
        cloth_cfg.pin_mode = physics::ClothPinMode::FourCorners;
        cloth_cfg.pin_top_corners = false;
        cloth_cfg.wind_strength = 2.85f;
        cloth_cfg.wind_turbulence = 0.95f;
        cloth_cfg.solver_iterations = 10;
        cloth_wind_yaw_deg_ = 32.0f;
        cloth_wind_pitch_deg_ = 14.0f;
        cloth_sync_scene_wind_ = false;

        CraftEntity e;
        e.name = std::format("Cloth_Sim_{:02d}", static_cast<int>(entities.size()) + 1);
        e.kind = EntityKind::Cloth;
        e.two_sided = true;
        e.position = pos;
        e.scale = {1.0f, 1.0f, 1.0f};
        e.local_center = {0.0f, 0.0f, 0.0f};
        e.casts_shadow = true;
        e.has_collider = false;
        apply_cloth_fabric_preset(world, e, cloth_fabric_type_, true);
        rebuild_cloth_mesh(world, e);
        entities.push_back(std::move(e));
        cloth_active_guid_ = ensure_entity_guid(entities.back());
        selected = static_cast<int>(entities.size()) - 1;
        inspect_sky = false;
        scene_dirty = true;
        play_spatial_ping(pos, 0.7f);
        toast("Added AAA XPBD Silk Cloth (44x44 + 512px PBR Weave + Live Wind!)");
        return selected;
    }


    // WP5: Unified FractureSystem-backed destructible wall spawner & gameplay hooks (replaces legacy LayeredDestructibleWall)
    int spawn_destructible_wall(renderer::WorldRenderer& world, Vec3 pos = {0.0f, 0.0f, -4.5f}) {
        const f32 base_y = ground_height_at(pos.x, pos.z);
        const Vec3 wp{pos.x, base_y, pos.z};
        if (bake_fracture_wall_custom(world, "WP5_Wall", fracture_ui_pattern_,
                                      physics::FractureMaterialPreset::Concrete,
                                      {2.0f, 1.4f, 0.22f}, static_cast<u32>(std::clamp(fracture_ui_cells_, 16.0f, 220.0f)),
                                      wp, base_y, true)) {
            physics_world_dirty_ = true;
            rebuild_rigid_body_world();
            apply_fracture_debug_colors(world);
            scene_dirty = true;
            world.invalidate_contact_ao();
            world.invalidate_shadows();
            play_spatial_ping(wp, 0.9f);
            toast("Spawned fracture wall - Window > Fracture Studio for debug views");
        }
        return selected;
    }

    void shatter_destructible_wall(renderer::WorldRenderer& world, CraftEntity& e, const Vec3& local_impact) {
        const Vec3 wp = e.position + local_impact;
        if (!fracture_bridge_) rebuild_rigid_body_world();
        fracture_sys_.apply_explosion(wp, fracture_ui_tnt_kg_);
        if (fracture_bridge_) fracture_bridge_->update();
        apply_fracture_debug_colors(world);
        emit_houdini_crack_burst(wp, 0.25f, fracture_ui_tnt_kg_ * 8000.0f);
        world.invalidate_shadows();
        play_spatial_ping(wp, 1.15f);
    }

    [[nodiscard]] bool wall_bullet_is_solid(const CraftEntity&, const Vec3&) const noexcept {
        return !fracture_placed_.empty();
    }

    void hit_destructible_wall_bullet(renderer::WorldRenderer& world, CraftEntity&,
                                      const Vec3& world_hit, const Vec3& world_dir) {
        Vec3 hp{};
        if (shoot_fracture_walls(world_hit - world_dir * 0.5f, world_dir, 4.0f, hp)) {
            apply_fracture_debug_colors(world);
            world.invalidate_shadows();
        }
    }
