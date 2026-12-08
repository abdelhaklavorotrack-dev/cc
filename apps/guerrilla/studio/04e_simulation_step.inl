    void step_rigid_body_world(renderer::WorldRenderer& world, f32 safe_dt) {
        NOVA_CPU_SCOPE("rigid_bodies");
        rigid_world_renderer_ = &world;
        prune_rigid_emitters();
        bool any_live_emitter = false;
        for (const auto& e : entities) {
            if (!e.visible || e.kind != EntityKind::RigidEmitter) continue;
            const auto* em = find_rigid_emitter(e.guid);
            if (e.emitter->cfg.active || (em && (!em->instances().empty() || (em->is_playback() && e.emitter->cache_autoplay)))) {
                any_live_emitter = true;
                break;
            }
        }
        if (editor_mode && !physics_sim_in_editor_ && !any_live_emitter) {
            // Physics is paused in the editor, but effects already spawned (Actor Studio VFX Preview) still play out.
            if (houdini_fx_any_active()) step_houdini_fx(world, safe_dt);
            return;
        }
        if (physics_world_dirty_ || (rigid_world_.bodies().empty() && !entities.empty())) {
            rebuild_rigid_body_world();
        }
        // Live Editor <-> Jolt Sync:
        // 1. Moving/rotating Static or Kinematic Collision Surfaces pushes live transforms into Jolt & wakes resting bodies!
        // 2. Grabbing a Dynamic Rigid Body with Gizmo or Dynamic W/E/R lets you lift, move, rotate & drop it LIVE!
        const bool user_manip = editor_mode && (active_gizmo_axis_ >= 0 || modal_transform_active_ || ortho_drag_pane_ >= 0);
        bool woke_from_surface = false;
        for (usize i = 0; i < entities.size(); ++i) {
            auto& e = entities[i];
            if (e.phys.body_id == physics::kInvalidBody) continue;
            const auto* b = rigid_world_.get_body(e.phys.body_id);
            if (!b) continue;
            const math::Quat q_ent = e.orientation();
            const f32 dp = math::length(e.position - b->position);
            const f32 qdot = std::abs(q_ent.x * b->rotation.x + q_ent.y * b->rotation.y +
                                      q_ent.z * b->rotation.z + q_ent.w * b->rotation.w);
            const bool moved = (dp > 1e-4f || qdot < 0.99999f);
            if (e.phys.body_type == physics::BodyType::Kinematic) {
                if (moved) {
                    rigid_world_.move_kinematic(e.phys.body_id, e.position, q_ent, safe_dt);
                    woke_from_surface = true;
                }
            } else if (e.phys.body_type == physics::BodyType::Static) {
                if (moved) {
                    rigid_world_.set_body_transform(e.phys.body_id, e.position, q_ent, true);
                    woke_from_surface = true;
                }
            } else if (user_manip && (static_cast<int>(i) == selected ||
                                      (gizmo_multi_starts_.contains(static_cast<int>(i))))) {
                rigid_world_.set_body_transform(e.phys.body_id, e.position, q_ent, true);
                woke_from_surface = true;
            }
        }
        if (woke_from_surface) rigid_world_.wake_all();

        // Apply exact Archimedes Buoyancy + hydrodynamic drag from all active Water Surfaces BEFORE Jolt step!
        buoyancy_sim_time_ += safe_dt;
        if (jolt_buoyancy_ && jolt_buoyancy_->body_count() > 0u) {
            struct ActiveWaterRect { f32 min_x, max_x, min_z, max_z, y; };
            std::vector<ActiveWaterRect> wrects;
            for (const auto& we : entities) {
                if (!we.visible || we.kind != EntityKind::Water || !we.water_buoyancy_enabled) continue;
                const f32 hx = std::max(1.0f, we.half_extents.x * std::abs(we.scale.x));
                const f32 hz = std::max(1.0f, we.half_extents.z * std::abs(we.scale.z));
                const Vec3 wc = we.world_center();
                wrects.push_back({wc.x - hx, wc.x + hx, wc.z - hz, wc.z + hz, we.position.y});
            }
            if (!wrects.empty()) {
                const f32 amp = std::max(0.0f, water_settings.wave_height) * 0.45f;
                const f32 t = buoyancy_sim_time_;
                const f32 k1 = 0.42f, w1 = 2.05f;
                const f32 k2 = 0.71f, w2 = 2.65f;
                auto sample_water = [this, &wrects, amp, t, k1, w1, k2, w2](f32 x, f32 z) -> physics::WaterSurfaceSample {
                    f32 best_y = -1.0e5f;
                    bool found = false;
                    for (const auto& r : wrects) {
                        if (x >= r.min_x && x <= r.max_x && z >= r.min_z && z <= r.max_z) {
                            if (!found || r.y > best_y) { best_y = r.y; found = true; }
                        }
                    }
                    if (!found) return {-1.0e5f, 0.0f};
                    if (gpu_ocean_enabled_ && rigid_world_renderer_ && rigid_world_renderer_->ocean_sim()) {
                        const auto* os = rigid_world_renderer_->ocean_sim();
                        return {best_y + os->height_at(x, z), os->vertical_velocity_at(x, z)};
                    }
                    const f32 ph1 = (x * 0.85f + z * 0.52f) * k1 - t * w1;
                    const f32 ph2 = (-x * 0.48f + z * 0.88f) * k2 - t * w2;
                    const f32 h = best_y + amp * (0.65f * std::sin(ph1) + 0.35f * std::sin(ph2));
                    const f32 vy = amp * (-0.65f * w1 * std::cos(ph1) - 0.35f * w2 * std::cos(ph2));
                    return {h, vy};
                };
                jolt_buoyancy_->apply(sample_water, safe_dt);
            }
        }
        // Step all live NOVA Rigid Body Emitters (spawn new bodies + apply Force Fields + advance cache playback) BEFORE Jolt step!
        for (auto& e : entities) {
            if (!e.visible || e.kind != EntityKind::RigidEmitter) continue;
            (void)resolve_emitter_mesh(e, world);
            if (e.emitter->color_variation) ensure_rigid_emitter_palettes(world);
            sync_emitter_variant_specs(e);
            auto& em = get_or_create_rigid_emitter(e);
            if (em.is_playback()) {
                if (e.emitter->cache_autoplay) em.advance_playback(safe_dt, 60.0f, true);
                continue;
            }
            auto cfg_scaled = e.emitter->cfg;
            const f32 sc_m = std::clamp(cfg_scaled.scene_scale, 0.10f, 5.0f);
            cfg_scaled.shape_extents = {
                cfg_scaled.shape_extents.x * std::abs(e.scale.x) * sc_m,
                cfg_scaled.shape_extents.y * std::abs(e.scale.y) * sc_m,
                cfg_scaled.shape_extents.z * std::abs(e.scale.z) * sc_m,
            };
            em.config() = cfg_scaled;
            // Sync live world positions/rotations of picked Forces -> Objects targets
            if (!e.emitter->force_object_guids.empty()) {
                std::vector<physics::RigidBodyEmitter::ForceTarget> targets;
                targets.reserve(e.emitter->force_object_guids.size());
                for (u64 tg : e.emitter->force_object_guids) {
                    for (const auto& o : entities) {
                        if (o.guid == tg && o.visible) {
                            const f32 rad = std::max({o.half_extents.x * std::abs(o.scale.x),
                                                      o.half_extents.y * std::abs(o.scale.y),
                                                      o.half_extents.z * std::abs(o.scale.z), 0.35f});
                            targets.push_back({o.position, o.orientation(), rad});
                            break;
                        }
                    }
                }
                em.set_force_targets(std::move(targets));
            } else if (em.force_target_count() > 0u) {
                em.set_force_targets({});
            }
            em.pre_step(rigid_world_, e.position, e.orientation(), safe_dt);
        }
        const u32 substeps = rigid_world_.step(safe_dt);
        if (substeps == 0u) return;

        bool any_moved = false;
        for (const auto& e : entities) {
            if (!e.visible || e.kind != EntityKind::RigidEmitter) continue;
            if (auto* em = find_rigid_emitter(e.guid)) {
                if (em->post_step(rigid_world_)) any_moved = true;
                if (e.emitter->cfg.emit_impact_events && !em->last_impacts().empty()) {
                    static u32 spk_rng = 0x5A17E3u;
                    auto srnd = [&]() noexcept -> f32 {
                        spk_rng = spk_rng * 1664525u + 1013904223u;
                        return static_cast<f32>((spk_rng >> 8u) & 0xFFFFFFu) / static_cast<f32>(0xFFFFFFu);
                    };
                    for (const auto& imp : em->last_impacts()) {
                        const int cnt = std::clamp(static_cast<int>(imp.impulse * 0.6f), 2, 6);
                        for (int k = 0; k < cnt && emitter_sparks_.size() < 256u; ++k) {
                            EmitterImpactSpark sp{};
                            sp.pos = imp.position + imp.normal * 0.04f;
                            sp.vel = imp.normal * (2.2f + srnd() * 3.8f) +
                                     Vec3{(srnd() - 0.5f) * 4.5f, 1.2f + srnd() * 2.5f, (srnd() - 0.5f) * 4.5f};
                            sp.color = {1.0f, 0.68f + srnd() * 0.28f, 0.22f + srnd() * 0.25f};
                            sp.max_age = 0.24f + srnd() * 0.30f;
                            sp.radius = 0.032f + srnd() * 0.025f;
                            sp.seed = 1.0f + srnd() * 99.0f;
                            emitter_sparks_.push_back(sp);
                        }
                    }
                }
            }
        }
        // Step HDR collision impact sparks
        for (usize si = 0; si < emitter_sparks_.size();) {
            auto& sp = emitter_sparks_[si];
            sp.age += safe_dt;
            if (sp.age >= sp.max_age) {
                emitter_sparks_[si] = emitter_sparks_.back();
                emitter_sparks_.pop_back();
                continue;
            }
            sp.vel = sp.vel + Vec3{0.0f, -14.0f, 0.0f} * safe_dt;
            sp.pos = sp.pos + sp.vel * safe_dt;
            ++si;
        }
        for (usize i = 0; i < entities.size(); ++i) {
            auto& e = entities[i];
            if (e.phys.body_id == physics::kInvalidBody) continue;
            if (e.phys.body_type != physics::BodyType::Dynamic) continue;
            if (user_manip && (static_cast<int>(i) == selected || gizmo_multi_starts_.contains(static_cast<int>(i)))) {
                continue; // Do not fight the user's active Gizmo / Dynamic W/E/R grab!
            }
            const auto* b = rigid_world_.get_body(e.phys.body_id);
            if (!b || b->is_sleeping) continue;
            Vec3 pos{};
            math::Quat rot{};
            rigid_world_.get_interpolated_transform(e.phys.body_id, pos, rot);
            if (math::length(pos - e.position) > 1e-4f ||
                std::abs(rot.x - e.rotation_quat.x) + std::abs(rot.y - e.rotation_quat.y) +
                std::abs(rot.z - e.rotation_quat.z) + std::abs(rot.w - e.rotation_quat.w) > 1e-4f) {
                e.position = pos;
                e.set_orientation(rot);
                any_moved = true;
            }
        }
        // Sync NOVA Engineering FractureSystem clusters -> piece entities & Wrecking Ball kinetic impacts!
        if (fracture_bridge_) {
            // Contact loads. Every new contact that touches a fracture body loads THAT body's cluster, found
            // through the Jolt user-data tag (CollisionEvent::fracture_body_a/b), and both sides are loaded when
            // two fracture bodies collide. This replaces two heuristics: (1) picking the cluster whose centre of
            // mass was within 2 m of the contact, which never matched a large anchored structure (so falling
            // floors could not crush the floors below), and (2) a per-frame "wrecking ball" proximity blast that
            // re-applied the full kinetic energy to every cluster on every frame (energy multiplied by
            // clusters x frames). Heavy balls now break walls through their real contact impulse.
            // The impact duration is a material property (~4 ms for stone / steel), not the frame time, so the
            // damage does not depend on the frame rate.
            constexpr f32 kImpactDurationS = 1.0f / 240.0f;
            constexpr f32 kMinImpulseNs = 12.0f; // ignore taps and settling contacts
            for (const auto& ev : rigid_world_.last_events()) {
                if (ev.type != physics::CollisionEventType::CollisionEnter || ev.impact_impulse < kMinImpulseNs) continue;
                const Vec3 impulse = ev.normal * ev.impact_impulse;
                for (const u64 fb : {ev.fracture_body_a, ev.fracture_body_b}) {
                    if (fb == 0u) continue;
                    const physics::FractureClusterId cid = fracture_bridge_->cluster_of(static_cast<physics::FractureBodyHandle>(fb));
                    if (cid != physics::kInvalidFractureCluster) {
                        fracture_sys_.apply_contact_impulse(cid, ev.point, impulse, kImpactDurationS);
                    }
                }
            }
            fracture_bridge_->update();
            // Out-of-the-Box Mega-Batch Vertex Sync: ONLY transform pieces whose cluster actually moved!
            for (auto& pw : fracture_placed_) {
                if (pw.runtime_id == physics::kInvalidFractureInstance || pw.mega_mesh.id == 0u || !pw.asset) continue;
                bool wall_dirty = false;
                const usize n_pieces = pw.piece_vert_offset.size();
                for (usize pi = 0; pi < n_pieces; ++pi) {
                    const u32 v_cnt = pw.piece_vert_count[pi];
                    if (v_cnt == 0u) continue;
                    const auto cid = fracture_sys_.cluster_of_piece(pw.runtime_id, static_cast<u32>(pi));
                    const auto* cl = fracture_sys_.cluster(cid);
                    if (!cl) continue;
                    const Vec3 p = cl->position;
                    const math::Quat q = cl->rotation;
                    if (math::length(p - pw.piece_last_pos[pi]) <= 1e-4f &&
                        std::abs(q.x - pw.piece_last_rot[pi].x) + std::abs(q.y - pw.piece_last_rot[pi].y) +
                        std::abs(q.z - pw.piece_last_rot[pi].z) + std::abs(q.w - pw.piece_last_rot[pi].w) <= 1e-4f) {
                        continue;
                    }
                    pw.piece_last_pos[pi] = p;
                    pw.piece_last_rot[pi] = q;
                    wall_dirty = true;
                    const physics::Mat3 R = physics::quat_to_mat3(math::normalize(q));
                    const u32 v0 = pw.piece_vert_offset[pi];
                    for (u32 k = 0; k < v_cnt; ++k) {
                        const renderer::Vertex& src = pw.base_verts[v0 + k];
                        renderer::Vertex& dst = pw.world_verts[v0 + k];
                        dst.position = p + Vec3{
                            R.c[0].x * src.position.x + R.c[1].x * src.position.y + R.c[2].x * src.position.z,
                            R.c[0].y * src.position.x + R.c[1].y * src.position.y + R.c[2].y * src.position.z,
                            R.c[0].z * src.position.x + R.c[1].z * src.position.y + R.c[2].z * src.position.z,
                        };
                        dst.normal = Vec3{
                            R.c[0].x * src.normal.x + R.c[1].x * src.normal.y + R.c[2].x * src.normal.z,
                            R.c[0].y * src.normal.x + R.c[1].y * src.normal.y + R.c[2].y * src.normal.z,
                            R.c[0].z * src.normal.x + R.c[1].z * src.normal.y + R.c[2].z * src.normal.z,
                        };
                    }
                }
                if (wall_dirty) {
                    world.update_vertices(pw.mega_mesh, pw.world_verts);
                    any_moved = true;
                }
            }
            // Emit Houdini micro-chips & volumetric seam dust from EVERY breaking bond (capped for 200 FPS lock!)
            const auto& breaks = fracture_sys_.bond_breaks();
            if (!breaks.empty()) {
                const usize stride = std::max<usize>(1u, breaks.size() / 40u);
                for (usize bi = 0; bi < breaks.size(); bi += stride) {
                    emit_houdini_crack_burst(breaks[bi].position, breaks[bi].area, breaks[bi].energy);
                }
                if (wall_audio_cooldown_ <= 0.0f) {
                    play_spatial_ping(breaks.front().position, 0.88f);
                    wall_audio_cooldown_ = 0.06f;
                }
            }
            // Detect heavy concrete chunks slamming into ground OR splashing into water (WP3 whitewater!)
            u32 slams = 0u;
            std::vector<physics::WhitewaterSourceSample> splash_sources;
            f32 water_surf_y = -1e6f;
            bool have_water_surf = false;
            for (const auto& we : entities) {
                if (we.visible && we.kind == EntityKind::Water) {
                    water_surf_y = std::max(water_surf_y, we.position.y);
                    have_water_surf = true;
                }
            }
            for (const auto& pw : fracture_placed_) {
                if (pw.runtime_id == physics::kInvalidFractureInstance) continue;
                for (const auto cid : fracture_sys_.clusters_of(pw.runtime_id)) {
                    const auto* cl = fracture_sys_.cluster(cid);
                    if (!cl || cl->anchored || cl->mass_kg < 8.0f) continue;
                    const Vec3 com = fracture_sys_.cluster_world_com(cid);
                    const f32 gy = ground_height_at(com.x, com.z);
                    auto it = fracture_prev_cluster_y_.find(static_cast<u32>(cid));
                    const f32 prev_y = (it != fracture_prev_cluster_y_.end()) ? it->second : com.y;
                    fracture_prev_cluster_y_[static_cast<u32>(cid)] = com.y;
                    if (have_water_surf && prev_y > water_surf_y && com.y <= water_surf_y) {
                        const f32 vy = (com.y - prev_y) / std::max(safe_dt, 1e-4f);
                        physics::WhitewaterSourceSample ws{};
                        ws.position = {com.x, water_surf_y + 0.04f, com.z};
                        ws.velocity = {0.0f, std::min(6.0f, std::abs(vy) * 0.65f + 1.2f), 0.0f};
                        ws.normal = {0.0f, 1.0f, 0.0f};
                        ws.trapped_air = 0.85f;
                        ws.wave_crest = 0.70f;
                        splash_sources.push_back(ws);
                        play_spatial_ping(ws.position, 0.72f);
                    }
                    if (com.y < gy + 0.85f && (prev_y - com.y) > 0.055f && slams < 4u) {
                        emit_houdini_ground_slam({com.x, gy, com.z}, std::clamp(cl->mass_kg * 0.02f, 0.6f, 2.5f));
                        ++slams;
                    }
                }
            }
            if (!splash_sources.empty()) {
                (void)whitewater_sim_.emit(splash_sources, safe_dt);
            }
            if (whitewater_sim_.stats().active_total > 0u) {
                const f32 surf_h = have_water_surf ? water_surf_y : 0.0f;
                whitewater_sim_.step([surf_h](f32, f32) -> physics::WhitewaterSurfaceQueryResult {
                    return {surf_h, {0.0f, 0.0f, 0.0f}};
                }, safe_dt);
            }
            if (fracture_debug_view_ != FractureDebugView::None && (any_moved || !breaks.empty())) {
                apply_fracture_debug_colors(world);
            }
        }
        step_houdini_fx(world, safe_dt);
        // Trigger spatial audio ping on hard impacts!
        for (const auto& ev : rigid_world_.last_events()) {
            if (ev.type == physics::CollisionEventType::CollisionEnter && ev.impact_impulse > 18.0f && wall_audio_cooldown_ <= 0.0f) {
                play_spatial_ping(ev.point, std::clamp(0.75f + ev.impact_impulse * 0.008f, 0.75f, 1.45f));
                wall_audio_cooldown_ = 0.08f;
            }
        }
        if (any_moved) {
            world.invalidate_shadows();
        }
    }

    void step_live_simulations(renderer::WorldRenderer& world, const Vec3& cam_pos,
                               const Vec3& cam_fwd, const Vec3& cam_up, f32 dt = 1.0f / 60.0f,
                               const platform::Input* live_input = nullptr) {
        NOVA_CPU_SCOPE("simulation");
        if (!editor_mode && dt <= 0.0f) return; // Phase H.1: the game is paused / over - the world holds still
        const f32 safe_dt = std::clamp(dt, 0.001f, 0.033f);
        step_rigid_body_world(world, safe_dt);
        update_water_fx(safe_dt); // ripples + foam where bodies hit / float in / move through water
        cloth_ui_time_ += safe_dt;
        cloth_step_ms_ = 0.0f;
        cloth_live_count_ = 0;
        for (auto& e : entities) {
            if (!e.visible) continue;
            if (e.kind == EntityKind::Cloth) {
                bind_cloth(world, e); // each cloth entity steps its own solver exactly once per frame
                ++cloth_live_count_;
                std::vector<physics::ClothSphereCollider> cloth_spheres;
                std::vector<physics::ClothBoxCollider> cloth_boxes;
                std::vector<physics::ClothCapsuleCollider> cloth_capsules;
                std::vector<physics::ClothCylinderCollider> cloth_cylinders;
                {
                    // Gizmo-dragging the cloth moves its frame. Carry the free nodes back to where they are in the
                    // world, so only the pins move and the cloth is PULLED (with collisions) instead of teleported.
                    const Mat4 m_now = e.model_matrix();
                    const u64 cg = ensure_entity_guid(e);
                    const auto pit = cloth_prev_model_.find(cg);
                    if (pit != cloth_prev_model_.end()) {
                        bool moved = false;
                        for (int a = 0; a < 4 && !moved; ++a)
                            for (int b2 = 0; b2 < 4; ++b2)
                                if (std::abs(pit->second.m[a][b2] - m_now.m[a][b2]) > 1e-6f) { moved = true; break; }
                        if (moved && !cloth_reset_pending_) {
                            cloth_frame_delta_ = math::inverse_affine(m_now) * pit->second;
                            cloth_frame_moved_ = true;
                            cloth_sim_.carry_free_nodes(cloth_frame_delta_);
                        }
                    }
                    cloth_prev_model_[cg] = m_now;
                    cloth_reset_pending_ = false;
                }
                if (cloth_scene_collisions_) {
                    // Colliders are built in the cloth's local space through the exact inverse of its
                    // drawn transform, so rotated cloths and rotated props collide correctly (OBB).
                    const Mat4 to_local = math::inverse_affine(e.model_matrix());
                    const Vec3 l0 = math::transform_point(to_local, Vec3{});
                    auto local_dir = [&](const Vec3& d) { return math::transform_point(to_local, d) - l0; };
                    const f32 sy = std::max(std::abs(e.scale.y), 1e-4f);
                    const f32 g_world = ground_height_at(e.position.x, e.position.z);
                    cloth_ground_local_ = (g_world - e.position.y) / sy;
                    cloth_sim_.set_ground_y(cloth_ground_local_);
                    const f32 cloth_reach = std::max({e.half_extents.x * std::abs(e.scale.x),
                                                      e.half_extents.y * std::abs(e.scale.y),
                                                      e.half_extents.z * std::abs(e.scale.z)}) + 3.0f;
                    for (const auto& other : entities) {
                        if (&other == &e || !other.visible) continue;
                        if (other.kind != EntityKind::Mesh && other.kind != EntityKind::GridBox) continue;
                        const Vec3 he{std::abs(other.half_extents.x * other.scale.x),
                                      std::abs(other.half_extents.y * other.scale.y),
                                      std::abs(other.half_extents.z * other.scale.z)};
                        if (he.x < 0.02f || he.y < 0.02f || he.z < 0.02f) continue;
                        const Vec3 oc = other.world_center();
                        if (math::length(oc - e.position) > cloth_reach + math::length(he)) continue;
                        const Mat4 R = other.rotation_matrix();
                        const Vec3 wx = math::transform_point(R, Vec3{he.x, 0.0f, 0.0f});
                        const Vec3 wy = math::transform_point(R, Vec3{0.0f, he.y, 0.0f});
                        const Vec3 wz = math::transform_point(R, Vec3{0.0f, 0.0f, he.z});
                        const Vec3 lx = local_dir(wx), ly = local_dir(wy), lz = local_dir(wz);
                        const f32 hx = math::length(lx), hy = math::length(ly), hz = math::length(lz);
                        if (hx < 1e-5f || hy < 1e-5f || hz < 1e-5f) continue;
                        const u8 shp = cloth_shape_of(other);
                        if (shp == 1u) { // sphere
                            cloth_spheres.push_back({math::transform_point(to_local, oc), (hx + hy + hz) / 3.0f});
                            continue;
                        }
                        if (shp == 2u && std::abs(hx - hz) < 0.08f * std::max(hx, hz)) { // round cylinder along local Y
                            cloth_cylinders.push_back({math::transform_point(to_local, oc), ly * (1.0f / hy), 0.5f * (hx + hz), hy});
                            continue;
                        }
                        cloth_boxes.push_back(physics::ClothBoxCollider::make_oriented(
                            math::transform_point(to_local, oc), Vec3{hx, hy, hz},
                            lx * (1.0f / hx), ly * (1.0f / hy), lz * (1.0f / hz)));
                    }
                    // Player body & live AI Pawn capsules in Play Mode (uses true pawn feet_pos so BOTH FPS & TPS collide!)
                    if (!editor_mode) {
                        const f32 inv_s = 3.0f / std::max(std::abs(e.scale.x) + std::abs(e.scale.y) + std::abs(e.scale.z), 1e-4f);
                        const Vec3 p_feet = pawn_sys_.state.feet_pos;
                        cloth_capsules.push_back({math::transform_point(to_local, p_feet + Vec3{0.0f, 0.18f, 0.0f}),
                                                  math::transform_point(to_local, p_feet + Vec3{0.0f, 1.55f, 0.0f}),
                                                  0.34f * inv_s});
                        for (const auto& npc : ai_npcs_) {
                            if (!npc || !npc->brain.alive()) continue;
                            const Vec3 af = npc->sys.state.feet_pos;
                            if (math::length(af - e.position) > cloth_reach + 2.0f) continue;
                            cloth_capsules.push_back({math::transform_point(to_local, af + Vec3{0.0f, 0.18f, 0.0f}),
                                                      math::transform_point(to_local, af + Vec3{0.0f, 1.55f, 0.0f}),
                                                      0.32f * inv_s});
                        }
                    }
                } else {
                    cloth_ground_local_ = -100000.0f;
                    cloth_sim_.set_ground_y(-100000.0f);
                }

                // Per-cloth 3D Scene Wind coupling (works for EVERY cloth with Sync Scene Wind ON!)
                if (wind_env.drive_cloth && cloth_sync_scene_wind_) {
                    const Vec3 w_here = sample_wind_vector(e.position) * 0.14f;
                    const f32 wlen = math::length(w_here);
                    cloth_cfg.wind = wlen > 1e-4f ? w_here * (1.0f / wlen) : Vec3{1.0f, 0.0f, 0.0f};
                    cloth_cfg.wind_strength = std::clamp(wind_env.strength * 0.025f, 0.05f, 4.0f);
                }

                // Rotate world-space Gravity & Wind into the cloth's local frame (fixes rotated curtains/flags!)
                const Mat4 rot_m = e.rotation_matrix();
                auto world_to_local_dir = [&](const Vec3& v) -> Vec3 {
                    return {
                        rot_m.m[0][0] * v.x + rot_m.m[0][1] * v.y + rot_m.m[0][2] * v.z,
                        rot_m.m[1][0] * v.x + rot_m.m[1][1] * v.y + rot_m.m[1][2] * v.z,
                        rot_m.m[2][0] * v.x + rot_m.m[2][1] * v.y + rot_m.m[2][2] * v.z,
                    };
                };
                const Vec3 local_gravity = world_to_local_dir(cloth_cfg.gravity);
                const Vec3 local_wind = world_to_local_dir(cloth_cfg.wind);
                cloth_sim_.set_physics_params(cloth_cfg.mass, cloth_cfg.stiffness, cloth_cfg.bending,
                                              cloth_cfg.damping, local_gravity);
                cloth_sim_.set_wind_params(local_wind, cloth_cfg.wind_strength, cloth_cfg.wind_turbulence);

                if (cloth_gpu_enabled_ && step_cloth_on_gpu(world, e, safe_dt, local_gravity, local_wind,
                                                            cloth_spheres, cloth_boxes, cloth_cylinders, cloth_capsules)) {
                    cloth_frame_moved_ = false;
                    continue; // GPU wrote the mesh; the CPU solver and CPU upload are skipped for this cloth
                }
                cloth_frame_moved_ = false;
                cloth_sim_.set_cylinder_colliders(cloth_cylinders);
                const auto cloth_t0 = std::chrono::steady_clock::now();
                {
                    NOVA_CPU_SCOPE("cloth");
                    cloth_sim_.step(safe_dt, cloth_spheres, cloth_boxes, cloth_capsules);
                }
                cloth_step_ms_ += std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - cloth_t0).count();
                sync_cloth_mesh(world, e);
            }
        }
        if (selected >= 0 && selected < static_cast<int>(entities.size()) &&
            entities[static_cast<usize>(selected)].kind == EntityKind::Cloth) {
            bind_cloth(world, entities[static_cast<usize>(selected)]);
        }
        // ---- Glass bottle liquid: modal sloshing + pour tilt + drinking cup + buoyant ice + cork
        if (bottle_entity_ >= 0 && bottle_entity_ < static_cast<int>(entities.size()) &&
            entities[static_cast<usize>(bottle_entity_)].mesh.id == m_bottle_.id) {
            auto& B = entities[static_cast<usize>(bottle_entity_)];
            const f32 us = std::max({std::abs(B.scale.x), std::abs(B.scale.y), std::abs(B.scale.z), 1e-4f});
            pour_anim_t_ += safe_dt;

            // Smooth Pour Tilt animation: lifts & tilts bottle toward GlassCup and pours a real liquid stream!
            const f32 prev_pour = pour_tilt_cur_;
            pour_tilt_cur_ += (ui_pour_tilt_ - pour_tilt_cur_) * std::min(1.0f, safe_dt * 6.5f);
            if (ui_pour_tilt_ > 0.02f && !liquid_sim_.cork_out()) {
                liquid_sim_.set_cork_out(true); // auto-uncork when tilting to pour
            }
            if (pour_tilt_cur_ > 0.005f) {
                const f32 sm = pour_tilt_cur_ * pour_tilt_cur_ * (3.0f - 2.0f * pour_tilt_cur_);
                // Tilt smoothly up to -122 deg so the liquid genuinely reaches the neck & pours downward!
                B.rotation_deg.z = -122.0f * sm;
                // Lift & lean bottle toward GlassCup so the pouring lip hovers right above the cup rim
                B.position = bottle_base_pos_ + Vec3{-0.035f * sm * us, 0.195f * sm * us, 0.0f};
            } else {
                if (prev_pour > 0.005f) {
                    B.rotation_deg.z = 0.0f;
                    B.position = bottle_base_pos_;
                } else {
                    bottle_base_pos_ = B.position;
                }
            }

            const Mat4 Rinv = math::rotate({0, 0, 1}, -math::radians(B.rotation_deg.z))
                            * math::rotate({1, 0, 0}, -math::radians(B.rotation_deg.x))
                            * math::rotate({0, 1, 0}, -math::radians(B.rotation_deg.y));
            const Vec3 g_local = math::transform_point(Rinv, Vec3{0.0f, -9.81f, 0.0f});
            Vec3 accel_w{0, 0, 0};
            if (bottle_have_prev_) {
                const Vec3 vel = (B.position - bottle_prev_pos_) * (1.0f / std::max(safe_dt, 1e-3f));
                accel_w = (vel - bottle_prev_vel_) * (1.0f / std::max(safe_dt, 1e-3f));
                const f32 am = math::length(accel_w);
                if (am > 60.0f) accel_w = accel_w * (60.0f / am);
                bottle_prev_vel_ = vel;
            } else {
                bottle_have_prev_ = true;
                bottle_prev_vel_ = {0, 0, 0};
            }
            bottle_prev_pos_ = B.position;
            const Vec3 a_local = math::transform_point(Rinv, accel_w);
            liquid_sim_.config().damping = ui_damping_;
            liquid_sim_.config().bubble_rate = ui_bubbles_;
            liquid_sim_.step(safe_dt, g_local, a_local);

            const Mat4 R = B.rotation_matrix();

            // Keep GlassCup aligned beside the bottle's resting base (scales with bottle!)
            const bool have_cup = (cup_entity_ >= 0 && cup_entity_ < static_cast<int>(entities.size()));
            Vec3 cup_pos = bottle_base_pos_ + Vec3{0.165f * us, 0.0f, 0.0f};
            if (have_cup) {
                auto& Cup = entities[static_cast<usize>(cup_entity_)];
                Cup.scale = B.scale;
                if (pour_tilt_cur_ <= 0.005f) {
                    // Preserve user's custom cup offset if they moved it, else track bottle scale
                    cup_pos = Cup.position;
                } else {
                    cup_pos = Cup.position;
                }
            }

            // Pouring flow: starts once bottle is genuinely tilted past ~70 deg (pour_tilt_cur_ > 0.45)
            const bool pouring = liquid_sim_.cork_out() && pour_tilt_cur_ > 0.45f && liquid_sim_.fill() > 0.005f;
            if (pouring) {
                const f32 rate = std::clamp((pour_tilt_cur_ - 0.45f) / 0.55f, 0.0f, 1.0f) * 0.22f;
                const f32 dvol = std::min(liquid_sim_.fill(), rate * safe_dt);
                liquid_sim_.config().fill = std::max(0.0f, liquid_sim_.fill() - dvol);
                liquid_cfg_.fill = liquid_sim_.fill();
                cup_fill_ = std::min(0.92f, cup_fill_ + dvol * 1.45f);
            }

            // Update CupLiquid inside GlassCup
            if (cup_liquid_entity_ >= 0 && cup_liquid_entity_ < static_cast<int>(entities.size())) {
                auto& CL = entities[static_cast<usize>(cup_liquid_entity_)];
                CL.visible = have_cup && cup_fill_ > 0.008f;
                CL.position = cup_pos + Vec3{0.0f, 0.011f * us, 0.0f};
                CL.scale = {B.scale.x, std::max(0.005f, B.scale.y * cup_fill_), B.scale.z};
            }

            // Update Parabolic PourStream from bottle lip downward into cup water surface
            if (pour_stream_entity_ >= 0 && pour_stream_entity_ < static_cast<int>(entities.size())) {
                auto& PS = entities[static_cast<usize>(pour_stream_entity_)];
                PS.visible = pouring && have_cup;
                if (PS.visible) {
                    const Vec3 lip_w = B.position + math::transform_point(R, Vec3{0.0f, 0.288f * B.scale.y, 0.0f});
                    const f32 surf_y = cup_pos.y + (0.011f + 0.095f * cup_fill_) * us;
                    const Vec3 target_w{cup_pos.x, surf_y, cup_pos.z};
                    const Vec3 delta = target_w - lip_w;
                    const f32 dx = std::max(0.008f * us, std::hypot(delta.x, delta.z));
                    const f32 dy = std::max(0.025f * us, lip_w.y - target_w.y);
                    const f32 yaw_deg = -math::degrees(std::atan2(delta.z, delta.x));
                    const f32 pulse = 1.0f + 0.08f * std::sin(pour_anim_t_ * 24.0f);
                    PS.position = lip_w;
                    PS.rotation_deg = {0.0f, yaw_deg, 0.0f};
                    PS.scale = {dx, dy, 0.13f * us * pulse};
                }
            }

            // Update IceCubes: float buoyantly inside GlassCup (just like Glass Bottle (10).html!)
            for (usize i = 0; i < liquid_sim_.ice().size() && i < 3; ++i) {
                const int ei = ice_entity_[i];
                if (ei < 0 || ei >= static_cast<int>(entities.size())) continue;
                auto& e = entities[static_cast<usize>(ei)];
                const f32 fi = static_cast<f32>(i);
                const f32 ang = fi * 2.15f + pour_anim_t_ * (0.28f + 0.08f * fi);
                const f32 rad = (liquid_sim_.ice().size() == 1 ? 0.004f : 0.0145f) * us;
                const f32 bob = std::sin(pour_anim_t_ * (2.6f + 0.7f * fi) + fi * 1.9f) * 0.0022f * us;
                const f32 liq_h = (0.011f + 0.095f * std::max(cup_fill_, 0.14f)) * us;
                const f32 ice_y = std::max(cup_pos.y + 0.024f * us, cup_pos.y + liq_h - 0.005f * us + bob);
                e.position = {cup_pos.x + std::cos(ang) * rad, ice_y, cup_pos.z + std::sin(ang) * rad};
                e.rotation_deg = {
                    14.0f * std::sin(pour_anim_t_ * 1.7f + fi * 2.1f),
                    math::degrees(ang),
                    11.0f * std::cos(pour_anim_t_ * 1.4f + fi * 1.3f)
                };
                e.scale = B.scale;
            }

            // Update BottleCork: properly scaled with B.scale so it ALWAYS sits snugly in the neck!
            if (cork_entity_ >= 0 && cork_entity_ < static_cast<int>(entities.size())) {
                auto& C = entities[static_cast<usize>(cork_entity_)];
                C.visible = !liquid_sim_.cork_out();
                C.position = B.position + math::transform_point(R, Vec3{0.0f, 0.278f * B.scale.y, 0.0f});
                C.rotation_deg = B.rotation_deg;
                C.scale = B.scale;
            }
        }

        // ---- District Strike: Incoming Missile + HDR Volumetric Fire/Smoke/Dust + Multi-Building Voronoi RBD
        if (strike_missile_active_) {
            strike_missile_t_ += safe_dt * strike_rocket_speed_;
            const f32 t = std::clamp(strike_missile_t_, 0.0f, 1.0f);
            const Vec3 mpos = strike_missile_start_ * (1.0f - t) + strike_target_ * t;
            const Vec3 mdir = math::normalize(strike_target_ - strike_missile_start_);
            if (strike_missile_ent_ >= 0 && strike_missile_ent_ < static_cast<int>(entities.size())) {
                auto& M = entities[static_cast<usize>(strike_missile_ent_)];
                M.position = mpos;
                M.rotation_deg = {48.0f, -45.0f, 0.0f};
            }
            if (strike_flash_ent_ >= 0 && strike_flash_ent_ < static_cast<int>(entities.size())) {
                entities[static_cast<usize>(strike_flash_ent_)].position = mpos;
            }
            // Emit dense volumetric rocket exhaust smoke trail!
            strike_trail_accum_ += safe_dt;
            while (strike_trail_accum_ >= 0.018f) {
                strike_trail_accum_ -= 0.018f;
                strike_vfx_.spawn_trail_puff(mpos, mdir);
            }
            if (t >= 1.0f) {
                strike_missile_active_ = false;
                if (strike_missile_ent_ >= 0 && strike_missile_ent_ < static_cast<int>(entities.size())) {
                    entities[static_cast<usize>(strike_missile_ent_)].visible = false;
                }
                strike_pending_detonate_ = true;
            }
        }
        if (strike_fx_age_ >= 0.0f) {
            strike_fx_age_ += safe_dt;
            if (strike_flash_ent_ >= 0 && strike_flash_ent_ < static_cast<int>(entities.size())) {
                auto& FL = entities[static_cast<usize>(strike_flash_ent_)];
                const f32 fade = std::exp(-strike_fx_age_ * 2.4f);
                FL.light->intensity = 920.0f * strike_power_ * fade;
                FL.visible = (fade > 0.01f);
            }
            if (strike_fx_age_ > 9.0f) strike_fx_age_ = -1.0f;
        }
        if (strike_slowmo_timer_ > 0.0f) {
            strike_slowmo_timer_ = std::max(0.0f, strike_slowmo_timer_ - safe_dt);
        }
        if (strike_shake_trauma_ > 0.0f) {
            strike_shake_trauma_ = std::max(0.0f, strike_shake_trauma_ - safe_dt * 1.4f);
        }
        script_cam_pos_ = cam_pos;
        const f32 sim_scale = ((strike_slowmo_ && strike_slowmo_timer_ > 0.0f) ? 0.24f : 1.0f) *
                              std::clamp(exp_studio_.time_scale, 0.05f, 1.0f);
        const f32 sim_dt = safe_dt * sim_scale;
        strike_vfx_.step(sim_dt);
        // Step ExplosionSystem (Air Raid falling bombs, 3D GPU Fluid, 768 bouncing HDR sparks/embers, speed-of-sound audio cues!)
        explosion_sys_.set_ground_y(destructible_ground_y_);
        explosion_sys_.set_collision_query(&Studio::explosion_ray_thunk, this);
        explosion_sys_.step(sim_dt, cam_pos);
        if (strike_shake_) {
            // Blast shock -> camera trauma, strongest in the first moments and fading with distance.
            u32 vis_n = 0;
            const auto vis = explosion_sys_.visuals(vis_n);
            for (u32 vi = 0; vi < vis_n; ++vi) {
                if (vis[vi].age > 0.12f) continue;
                const f32 d = math::length(vis[vi].origin - cam_pos);
                const f32 atten = std::clamp(1.0f - d / 60.0f, 0.0f, 1.0f);
                strike_shake_trauma_ = std::max(strike_shake_trauma_, 0.9f * atten * std::clamp(vis[vi].shock_strength, 0.0f, 1.0f));
            }
        }
        {
            // Muzzle-flash / live fire RT light (brightest blast or flickering volumetric fire wins!).
            u32 fl_n = 0;
            const auto fl_vis = explosion_sys_.visuals(fl_n);
            bool want_light = false;
            Vec3 light_pos{};
            Vec3 light_col{1.0f, 0.52f, 0.16f};
            f32 light_int = 0.0f;
            f32 light_rng = 18.0f;

            if (exp_studio_.enable_rt_flash) {
                int best = -1;
                for (u32 vi = 0; vi < fl_n; ++vi) {
                    if (best < 0 || fl_vis[vi].light_intensity > fl_vis[static_cast<usize>(best)].light_intensity) best = static_cast<int>(vi);
                }
                if (best >= 0 && fl_vis[static_cast<usize>(best)].light_intensity > 0.05f &&
                    (strike_air_raid_active_ || strike_fx_age_ < 0.0f)) {
                    const auto& v = fl_vis[static_cast<usize>(best)];
                    want_light = true;
                    light_pos = v.origin + Vec3{0.0f, 1.5f, 0.0f};
                    light_col = v.light_color;
                    light_int = v.light_intensity * 28.0f * (0.6f + 0.4f * strike_power_);
                    light_rng = std::max(v.light_radius * 3.0f, 18.0f);
                }
                // Check live Pyro Fireball light bounce!
                if (exp_studio_.pyro_fire_light > 0.02f) {
                    const f32 pl = exp_studio_.pyro_fire_light * 58.0f * exp_studio_.look.fire_intensity;
                    if (pl > light_int) {
                        want_light = true;
                        light_pos = exp_studio_.pyro_light_pos;
                        const u8 pal = exp_studio_.look.fire_palette;
                        light_col = (pal == 3u) ? Vec3{0.35f, 1.0f, 0.25f}
                                  : (pal == 4u) ? Vec3{0.35f, 0.72f, 1.0f}
                                  : Vec3{1.0f, 0.50f, 0.14f};
                        light_int = pl;
                        light_rng = std::max(exp_studio_.blast_radius * 4.5f, 26.0f);
                    }
                }
                // Check live AAA blasts (works even while paused / scrubbing Timeline!)
                for (const auto& ab : exp_studio_.aaa_blasts) {
                    const auto cv = aaa_eval_curves(ab.age, ab.style, ab.scale);
                    const f32 blast_l = (cv.flash * 42.0f + cv.glow * 18.0f) * exp_studio_.look.fire_intensity;
                    if (blast_l > light_int && blast_l > 0.4f) {
                        want_light = true;
                        light_pos = ab.ground_pos + Vec3{0.0f, ab.tower ? (1.5f + 0.35f * cv.cy) : std::max(1.2f, cv.cy), 0.0f};
                        light_col = (ab.palette == 3u) ? Vec3{0.35f, 1.0f, 0.25f}
                                  : (ab.palette == 4u) ? Vec3{0.35f, 0.72f, 1.0f}
                                  : Vec3{1.0f, ab.tower ? 0.50f : 0.56f, ab.tower ? 0.14f : 0.18f};
                        light_int = blast_l * (ab.tower ? 1.35f : 1.0f);
                        light_rng = std::max(cv.R * 6.5f, 22.0f);
                    }
                }
                // Fall back to brightest Continuous 3D Volumetric Fire with realistic organic flame flicker!
                for (const auto& lf : exp_studio_.live_fires) {
                    const f32 life_fade = (lf.remaining_sec > 0.0f && lf.remaining_sec < 3.0f)
                        ? std::clamp(lf.remaining_sec / 3.0f, 0.0f, 1.0f) : 1.0f;
                    const f32 flk = 0.80f + 0.14f * std::sin(lf.age * 13.7f * lf.flicker_speed + lf.seed)
                                          + 0.08f * std::sin(lf.age * 29.3f * lf.flicker_speed + lf.seed * 2.1f);
                    const f32 fl_i = lf.intensity * (5.0f + lf.radius * 5.5f) * flk * life_fade;
                    if (fl_i > light_int && fl_i > 0.3f) {
                        want_light = true;
                        light_pos = lf.position + Vec3{0.0f, lf.height * 0.45f + 0.35f, 0.0f};
                        light_col = (lf.palette == 3) ? Vec3{0.30f, 1.0f, 0.22f}
                                  : (lf.palette == 4) ? Vec3{0.38f, 0.78f, 1.0f}
                                  : Vec3{1.0f, 0.48f, 0.14f};
                        light_int = fl_i;
                        light_rng = std::max(lf.radius * 9.5f, 11.0f);
                    }
                }
            }
            if (explosion_flash_ent_ < 0 || explosion_flash_ent_ >= static_cast<int>(entities.size()) ||
                entities[static_cast<usize>(explosion_flash_ent_)].name != "ExplosionFlashLight") {
                explosion_flash_ent_ = -1;
                for (usize ei = 0; ei < entities.size(); ++ei) {
                    if (entities[ei].name == "ExplosionFlashLight") { explosion_flash_ent_ = static_cast<int>(ei); break; }
                }
            }
            if (want_light) {
                if (explosion_flash_ent_ < 0) {
                    CraftEntity fl;
                    fl.name = "ExplosionFlashLight";
                    fl.kind = EntityKind::PointLight;
                    fl.light->type = renderer::LightType::Point;
                    fl.casts_shadow = false;
                    fl.light->radius = 0.65f;
                    entities.push_back(std::move(fl));
                    explosion_flash_ent_ = static_cast<int>(entities.size()) - 1;
                }
                auto& FL = entities[static_cast<usize>(explosion_flash_ent_)];
                FL.position = light_pos;
                FL.light->color = light_col;
                FL.light->intensity = light_int;
                FL.light->range = light_rng;
                FL.visible = true;
            } else if (explosion_flash_ent_ >= 0) {
                entities[static_cast<usize>(explosion_flash_ent_)].visible = false;
            }
        }
        {
            const auto cues = explosion_sys_.consume_audio_cues();
            for (u32 ci = 0; ci < cues.count; ++ci) {
                const auto& c = cues.cues[ci];
                if (!c.active) continue;
                // Schedule physically delayed boom (distance / 343 m/s)
                delayed_booms_.push_back({c.origin, std::min(c.delay_seconds, 1.5f), strike_power_ * (0.75f + 0.5f * c.low_frequency)});
                // If this came from an Air Raid bomb impact, spawn Hybrid AAA 3D volumetric explosion + smoke streamers!
                if (strike_air_raid_active_) {
                    spawn_aaa_explosion_instance(c.origin, std::max(exp_studio_.blast_radius, 7.5f), 1, exp_studio_.look.fire_palette);
                    if (exp_studio_.engine_mode == 0) {
                        spawn_pyro_explosion(c.origin, std::max(exp_studio_.blast_radius, 8.5f), 1);
                    }
                    strike_vfx_.spawn_detonation(c.origin, strike_power_ * 0.95f, destructible_ground_y_);
                    // Find nearest intact building to shatter on bomb impact
                    int best_b = -1;
                    f32 best_d2 = 16.0f * 16.0f;
                    for (const auto& def : strike_section_defs_) {
                        if (def.shattered) continue;
                        const Vec3 d = def.center_offset - c.origin;
                        const f32 d2 = d.x * d.x + d.z * d.z;
                        if (d2 < best_d2) { best_d2 = d2; best_b = def.building_id; }
                    }
                    if (best_b >= 0) {
                        // Several bombs can land in one frame: queue extra targets instead of overwriting the single slot.
                        bool dup = (strike_pending_detonate_ && strike_target_bld_ == best_b);
                        for (const auto& q : strike_queue_) dup = dup || (q.first == best_b);
                        if (!dup) {
                            if (strike_pending_detonate_) {
                                strike_queue_.emplace_back(best_b, c.origin);
                            } else {
                                strike_target_bld_ = best_b;
                                strike_target_ = c.origin;
                                strike_from_raid_ = true;
                                strike_pending_detonate_ = true;
                            }
                        }
                    }
                }
            }
            if (strike_air_raid_active_ && explosion_sys_.scheduled_drop_count() == 0 && explosion_sys_.active_bomb_count() == 0) {
                strike_air_raid_active_ = false;
            }
            for (auto& db : delayed_booms_) {
                db.remaining -= sim_dt; // follows slow-motion like the visuals
                if (db.remaining <= 0.0f) {
                    play_explosion_boom(db.pos, db.power);
                    play_debris_cascade(db.pos);
                }
            }
            std::erase_if(delayed_booms_, [](const DelayedAudioCue& db) { return db.remaining <= 0.0f; });
        }
        // Detonations run here in the simulation step (they used to run inside the Scene-panel UI code, so they were
        // late or never happened when that panel was hidden, e.g. in Play mode). One building per frame.
        if (strike_pending_detonate_) {
            strike_pending_detonate_ = false;
            shatter_destructible(world);
        } else if (!strike_queue_.empty()) {
            strike_target_bld_ = strike_queue_.front().first;
            strike_target_ = strike_queue_.front().second;
            strike_queue_.erase(strike_queue_.begin());
            strike_from_raid_ = true;
            strike_pending_detonate_ = true;
        }

        // Update 3D Spatial Audio Listener, live 3D Water Pool Ambience & L/R Peak Meters!
        audio::AudioListener lis{};
        lis.position = cam_pos;
        lis.forward = cam_fwd;
        lis.up = cam_up;
        audio_world_.set_listener(lis);
        audio_world_.set_master_gain(sfx_enabled_ ? sfx_master_vol_ : 0.0f);

        // Find nearest visible Water body in the scene and drive gentle natural 3D spatial lapping water ambience!
        bool has_water = false;
        Vec3 nearest_water_pos{0.0f, 0.0f, 0.0f};
        f32 nearest_water_d2 = 1e30f;
        for (const auto& e : entities) {
            if (!e.visible || e.kind != EntityKind::Water) continue;
            // Clamp listener XZ into the pool rectangle so water sound surrounds you organically along the entire pool!
            const Vec3 c = e.world_center();
            const f32 hx = std::max(e.half_extents.x * e.scale.x, 0.5f);
            const f32 hz = std::max(e.half_extents.z * e.scale.z, 0.5f);
            const Vec3 closest{
                std::clamp(cam_pos.x, c.x - hx, c.x + hx),
                c.y,
                std::clamp(cam_pos.z, c.z - hz, c.z + hz)
            };
            const Vec3 d = closest - cam_pos;
            const f32 d2 = math::dot(d, d);
            if (d2 < nearest_water_d2) {
                nearest_water_d2 = d2;
                nearest_water_pos = closest;
                has_water = true;
            }
        }
        if (sfx_enabled_ && has_water && sfx_water_ambient_) {
            audio::AudioSource wsrc{};
            wsrc.position = nearest_water_pos;
            wsrc.gain = 0.20f;
            wsrc.pitch = 1.0f;
            wsrc.spatial_blend = 0.80f;
            wsrc.reverb_send = 0.0f;
            wsrc.air_absorption = 0.45f;
            wsrc.reference_distance = 2.6f;
            wsrc.max_distance = 24.0f;
            wsrc.rolloff = 1.15f;
            wsrc.looping = true;
            wsrc.bus = audio::AudioBus::Ambient;
            if (!water_ambient_voice_.valid() || !audio_world_.update(water_ambient_voice_, wsrc)) {
                water_ambient_voice_ = audio_world_.play(sfx_water_ambient_, wsrc);
            }
        } else if (water_ambient_voice_.valid()) {
            (void)audio_world_.stop(water_ambient_voice_);
            water_ambient_voice_ = {};
        }

        if (sfx_enabled_) {
            const f32 pk_l = std::clamp(audio_world_.peak_l() * 1.25f, 0.0f, 1.0f);
            const f32 pk_r = std::clamp(audio_world_.peak_r() * 1.25f, 0.0f, 1.0f);
            audio_meter_l = std::max(pk_l, audio_meter_l * 0.88f);
            audio_meter_r = std::max(pk_r, audio_meter_r * 0.88f);
        } else {
            audio_meter_l *= 0.85f;
            audio_meter_r *= 0.85f;
        }

        // ---- NOVA-Script: Full Sandboxed Lua 5.4.7 Gameplay Scripting v2 (Zero-Compile Hot-Reload!)
        script_input_ptr_ = live_input;
        script_world_ptr_ = &world;
        script_cam_pos_ = cam_pos;
        script_cam_fwd_ = cam_fwd;

        if (!script_cb_bound_) {
            script_cb_bound_ = true;
            nova::scripting::ScriptHostCallbacks scb{};
            scb.on_log = [](std::string_view msg) {
                NOVA_INFO("Lua", "{}", msg);
            };
            scb.on_toast = [this](std::string_view msg) {
                toast(std::string(msg));
            };
            scb.on_play_sound = [this](const Vec3& pos, f32 pitch) {
                play_spatial_ping(pos, pitch);
            };
            scb.is_key_down = [this](std::string_view k) {
                return query_script_key(script_input_ptr_, k, false);
            };
            scb.was_key_pressed = [this](std::string_view k) {
                return query_script_key(script_input_ptr_, k, true);
            };
            scb.raycast = [this](const Vec3& origin, const Vec3& dir, f32 max_dist, u64 ignore_uid) -> nova::scripting::ScriptRaycastHit {
                nova::scripting::ScriptRaycastHit out{};
                const f32 dlen = math::length(dir);
                if (dlen < 1e-5f || max_dist <= 0.0f) return out;
                const Vec3 ndir = dir * (1.0f / dlen);
                f32 best_t = max_dist;

                // 1) Jolt rigid-body BVH raycast
                if (const auto hit = rigid_world_.raycast(origin, ndir, max_dist)) {
                    u64 hit_uid = 0;
                    std::string hit_name = "World";
                    for (auto& e : entities) {
                        if (e.phys.body_id == hit->body) {
                            hit_uid = ensure_entity_guid(e);
                            hit_name = e.name;
                            break;
                        }
                    }
                    if (hit_uid == 0u || hit_uid != ignore_uid) {
                        best_t = hit->distance;
                        out.hit = true;
                        out.entity_uid = hit_uid;
                        out.entity_name = std::move(hit_name);
                        out.point = hit->point;
                        out.normal = hit->normal;
                        out.distance = hit->distance;
                    }
                }

                // 2) Scene entity AABB slab test (covers Smart Actors & props without Jolt bodies!)
                for (auto& e : entities) {
                    if (!e.visible || e.is_static_village) continue;
                    const u64 uid = ensure_entity_guid(e);
                    if (uid == ignore_uid) continue;
                    const Vec3 c = e.world_center();
                    const Vec3 he{
                        std::max(0.08f, std::abs(e.half_extents.x * e.scale.x)),
                        std::max(0.08f, std::abs(e.half_extents.y * e.scale.y)),
                        std::max(0.08f, std::abs(e.half_extents.z * e.scale.z)),
                    };
                    const Vec3 bmin = c - he;
                    const Vec3 bmax = c + he;
                    f32 tmin = 0.0f, tmax = best_t;
                    Vec3 hit_n{0.0f, 1.0f, 0.0f};
                    bool miss = false;
                    for (int axis = 0; axis < 3; ++axis) {
                        const f32 o = (&origin.x)[axis];
                        const f32 d = (&ndir.x)[axis];
                        const f32 mn = (&bmin.x)[axis];
                        const f32 mx = (&bmax.x)[axis];
                        if (std::abs(d) < 1e-6f) {
                            if (o < mn || o > mx) { miss = true; break; }
                        } else {
                            f32 t1 = (mn - o) / d;
                            f32 t2 = (mx - o) / d;
                            f32 sgn = -1.0f;
                            if (t1 > t2) { std::swap(t1, t2); sgn = 1.0f; }
                            if (t1 > tmin) {
                                tmin = t1;
                                hit_n = {0.0f, 0.0f, 0.0f};
                                (&hit_n.x)[axis] = sgn;
                            }
                            if (t2 < tmax) tmax = t2;
                            if (tmin > tmax) { miss = true; break; }
                        }
                    }
                    if (!miss && tmin > 0.001f && tmin < best_t) {
                        best_t = tmin;
                        out.hit = true;
                        out.entity_uid = uid;
                        out.entity_name = e.name;
                        out.point = origin + ndir * tmin;
                        out.normal = hit_n;
                        out.distance = tmin;
                    }
                }
                return out;
            };
            scb.add_impulse = [this](u64 uid, std::string_view name, const Vec3& impulse) -> bool {
                const int idx = find_entity_for_script(uid, name);
                if (idx < 0) return false;
                const auto& e = entities[static_cast<usize>(idx)];
                if (e.phys.body_id == physics::kInvalidBody) return false;
                rigid_world_.apply_impulse(e.phys.body_id, impulse);
                return true;
            };
            scb.damage_entity = [this](u64 uid, std::string_view name, f32 amount, const Vec3& hp, const Vec3& dir) -> bool {
                const int idx = find_entity_for_script(uid, name);
                if (idx < 0 || !script_world_ptr_) return false;
                auto& e = entities[static_cast<usize>(idx)];
                if (e.smart->enabled) {
                    return damage_smart_actor(idx, amount, hp, dir, *script_world_ptr_);
                }
                e.smart->health = std::max(0.0f, e.smart->health - amount);
                if (!e.script_path.empty() && e.script_enabled) {
                    fire_smart_actor_lua_event(e, "on_damage", "", amount, script_cam_pos_);
                }
                return true;
            };
            scb.find_entity = [this](u64 uid, std::string_view name_or_tag) -> std::optional<nova::scripting::ScriptEntityInfo> {
                const int idx = find_entity_for_script(uid, name_or_tag);
                if (idx < 0) return std::nullopt;
                auto& e = entities[static_cast<usize>(idx)];
                nova::scripting::ScriptEntityInfo info{};
                info.entity_uid = ensure_entity_guid(e);
                info.name = e.name;
                info.tag = e.tag;
                info.position = e.position;
                info.rotation_deg = e.rotation_deg;
                info.scale = e.scale;
                info.visible = e.visible;
                info.health = e.smart->health;
                info.max_health = e.smart->max_health;
                return info;
            };
            scb.find_entities_by_tag = [this](std::string_view tag) -> std::vector<nova::scripting::ScriptEntityInfo> {
                std::vector<nova::scripting::ScriptEntityInfo> res;
                for (auto& e : entities) {
                    if (e.tag == tag) {
                        nova::scripting::ScriptEntityInfo info{};
                        info.entity_uid = ensure_entity_guid(e);
                        info.name = e.name;
                        info.tag = e.tag;
                        info.position = e.position;
                        info.rotation_deg = e.rotation_deg;
                        info.scale = e.scale;
                        info.visible = e.visible;
                        info.health = e.smart->health;
                        info.max_health = e.smart->max_health;
                        res.push_back(std::move(info));
                    }
                }
                return res;
            };
            scb.set_entity_pos = [this](u64 uid, std::string_view name, const Vec3& pos) -> bool {
                const int idx = find_entity_for_script(uid, name);
                if (idx < 0) return false;
                entities[static_cast<usize>(idx)].position = pos;
                if (script_world_ptr_) script_world_ptr_->invalidate_shadows();
                return true;
            };
            scb.set_entity_visible = [this](u64 uid, std::string_view name, bool vis) -> bool {
                const int idx = find_entity_for_script(uid, name);
                if (idx < 0) return false;
                entities[static_cast<usize>(idx)].visible = vis;
                return true;
            };
            scb.spawn_prefab = [this](std::string_view prefab, const Vec3& pos, f32 yaw_deg) -> u64 {
                if (!script_world_ptr_ || prefab.empty()) return 0u;
                const std::filesystem::path root = asset_vfs_.root();
                const std::string ps(prefab);
                std::error_code ec;
                std::filesystem::path found;
                for (const std::filesystem::path& cand : {
                         root / std::filesystem::path(ps),
                         root / "Prefabs" / std::filesystem::path(ps),
                         root / "Prefabs" / (ps + ".nova.prefab.json"),
                         root / "Prefabs" / (ps + ".nova.actor.json")}) {
                    if (std::filesystem::exists(cand, ec)) {
                        found = cand;
                        break;
                    }
                }
                if (found.empty()) return 0u;
                const int idx = spawn_smart_actor_from_file(found, pos, yaw_deg, *script_world_ptr_);
                if (idx < 0 || idx >= static_cast<int>(entities.size())) return 0u;
                return ensure_entity_guid(entities[static_cast<usize>(idx)]);
            };
            scb.destroy_entity = [this](u64 uid, std::string_view name) -> bool {
                const int idx = find_entity_for_script(uid, name);
                if (idx < 0) return false;
                auto& e = entities[static_cast<usize>(idx)];
                if (e.is_static_village) return false;
                e.visible = false;
                e.script_enabled = false;
                pending_script_destroy_uids_.push_back(ensure_entity_guid(e));
                return true;
            };
            scb.send_event = [this](u64 uid, std::string_view name, std::string_view ev, std::string_view arg_s, f32 arg_n) -> bool {
                const int idx = find_entity_for_script(uid, name);
                if (idx < 0) return false;
                auto& e = entities[static_cast<usize>(idx)];
                if (e.script_path.empty() || !e.script_enabled) return false;
                fire_smart_actor_lua_event(e, ev, arg_s, arg_n, script_cam_pos_);
                return true;
            };
            scb.get_player_state = [this]() -> nova::scripting::ScriptPlayerState {
                nova::scripting::ScriptPlayerState ps{};
                ps.position = script_cam_pos_;
                ps.forward = script_cam_fwd_;
                ps.health = pawn_sys_.state.health;
                ps.max_health = pawn_sys_.state.max_health;
                ps.stamina = pawn_sys_.state.stamina;
                return ps;
            };
            scb.set_player_health = [this](f32 hp) {
                pawn_sys_.state.health = std::clamp(hp, 0.0f, std::max(pawn_sys_.state.max_health, 1.0f));
            };
            scb.damage_player = [this](f32 amount) {
                pawn_sys_.state.health = std::clamp(pawn_sys_.state.health - amount, 0.0f,
                                                       std::max(pawn_sys_.state.max_health, 1.0f));
            };
            scb.teleport_player = [this](const Vec3& pos) {
                pawn_sys_.state.feet_pos = pos;
                requested_cam_pos = pos;
                camera_reset_requested = true;
            };
            scb.on_var_changed = [this](std::string_view key, const nova::scripting::ScriptVar& val) {
                const std::string k(key);
                bool is_num = false;
                f32 num = 0.0f;
                if (const auto* d = std::get_if<f64>(&val)) {
                    pawn_sys_.blueprint.set_float_var(k, static_cast<f32>(*d));
                    num = static_cast<f32>(*d);
                    is_num = true;
                } else if (const auto* b = std::get_if<bool>(&val)) {
                    pawn_sys_.blueprint.set_bool_var(k, *b);
                    num = *b ? 1.0f : 0.0f;
                    is_num = true;
                }
                // Phase F.3: numbers are also level variables of the Actor Graphs (Var conditions, OnVarChanged).
                if (is_num && !var_bridge_busy_) {
                    var_bridge_busy_ = true;
                    actor_runtime_.set_var(k, num);
                    var_bridge_busy_ = false;
                }
            };
            scb.actor_signal = [this](u64 uid, std::string_view name, std::string_view tag, f32 value) -> bool {
                return lua_actor_signal(uid, name, tag, value);
            };
            scb.load_scene = [this](std::string_view scene_name) -> bool {
                if (scene_name.empty()) return false;
                pending_script_load_scene_ = std::string(scene_name);
                return true;
            };
            // Phase I.1: music & mixer
            scb.play_music = [this](std::string_view path, f32 fade) -> bool { return music_play(path, fade); };
            scb.stop_music = [this](f32 fade) { music_stop(fade); };
            scb.set_volume = [this](std::string_view bus, f32 v) -> bool { return mixer_set_volume(bus, v); };
            scb.get_volume = [this](std::string_view bus, f32& out) -> bool { return mixer_get_volume(bus, out); };
            scb.get_saves_dir = [this]() -> std::filesystem::path {
                const std::filesystem::path root = asset_vfs_.root();
                if (root.empty()) return std::filesystem::path("Saves");
                return root / "Saves";
            };
            scb.find_path = [this](const Vec3& s, const Vec3& g) -> std::vector<Vec3> {
                if (!script_world_ptr_) return {};
                return navmesh_find_path(*script_world_ptr_, s, g);
            };
            scb.ui_notify = [this](std::string_view title, std::string_view sub, std::string_view ch,
                                   f32 dur, std::string_view icon) {
                PendingScriptUiCmd c{};
                c.kind = PendingScriptUiCmd::Kind::Notify;
                c.a = std::string(title);
                c.b = std::string(sub);
                c.c = ch.empty() ? std::string("toast") : std::string(ch);
                c.d = std::string(icon);
                c.scalar = dur > 0.2f ? dur : 3.8f;
                game_ui_studio_.script_ui_queue.push_back(std::move(c));
            };
            scb.ui_panel = [this](std::string_view name, bool show) {
                PendingScriptUiCmd c{};
                c.kind = show ? PendingScriptUiCmd::Kind::ShowPanel : PendingScriptUiCmd::Kind::HidePanel;
                c.a = std::string(name);
                game_ui_studio_.script_ui_queue.push_back(std::move(c));
            };
            scb.ui_set_image = [this](std::string_view slot, std::string_view path) {
                set_game_ui_dynamic_image(slot, path);
            };
            scb.ui_world_marker = [this](std::string_view id, std::string_view tpl, const Vec3& pos,
                                         std::string_view title, f32 prog, bool clamp) {
                PendingScriptUiCmd c{};
                c.kind = PendingScriptUiCmd::Kind::WorldMarker;
                c.a = std::string(id);
                c.b = std::string(tpl);
                c.c = std::string(title);
                c.pos = pos;
                c.scalar = prog;
                c.flag = clamp;
                game_ui_studio_.script_ui_queue.push_back(std::move(c));
            };
            scb.ui_clear_markers = [this]() {
                PendingScriptUiCmd c{};
                c.kind = PendingScriptUiCmd::Kind::ClearMarkers;
                game_ui_studio_.script_ui_queue.push_back(std::move(c));
            };
            scb.trigger_explosion = [this](const Vec3& pos, f32 tnt_kg, f32 radius_m, int preset_id) {
                if (script_world_ptr_) {
                    trigger_realistic_explosion(*script_world_ptr_, pos, tnt_kg, radius_m, preset_id);
                }
            };
            scb.spawn_fire = [this](const Vec3& pos, f32 radius_m, f32 height_m, int preset_id, f32 duration_sec) {
                spawn_volumetric_fire(pos, radius_m, height_m, preset_id, duration_sec);
            };
            scb.extinguish_fire = [this](const Vec3& pos, f32 radius_m) {
                extinguish_fires_near(pos, radius_m);
            };
            script_engine_.set_callbacks(std::move(scb));
        }
        if (editor_mode != prev_script_editor_mode_) {
            if (editor_mode) {
                // Exited Play Mode -> cleanly reset script state so next Play starts fresh!
                script_engine_.reset_instances();
            }
            prev_script_editor_mode_ = editor_mode;
        }
        script_time_sec_ += safe_dt;
        nova::scripting::ScriptInputState sinp{};
        if (live_input) {
            sinp.key_e     = live_input->is_down(platform::Key::E);
            sinp.key_f     = live_input->is_down(platform::Key::F);
            sinp.key_space = live_input->is_down(platform::Key::Space);
            sinp.lmb       = live_input->is_down(platform::MouseButton::Left);
            sinp.rmb       = live_input->is_down(platform::MouseButton::Right);
            sinp.key_w     = live_input->is_down(platform::Key::W);
            sinp.key_a     = live_input->is_down(platform::Key::A);
            sinp.key_s     = live_input->is_down(platform::Key::S);
            sinp.key_d     = live_input->is_down(platform::Key::D);
            sinp.key_shift = live_input->is_down(platform::Key::LeftShift) || live_input->is_down(platform::Key::RightShift);
            sinp.key_ctrl  = live_input->is_down(platform::Key::LeftCtrl) || live_input->is_down(platform::Key::RightCtrl);
            sinp.key_r     = live_input->is_down(platform::Key::R);
            sinp.mouse_dx  = live_input->mouse_dx();
            sinp.mouse_dy  = live_input->mouse_dy();
        }

        // Snapshot scripted entity UIDs first so nova.spawn_prefab / nova.destroy_entity never invalidate iterators!
        std::vector<u64> script_uids;
        script_uids.reserve(entities.size());
        for (auto& e : entities) {
            if (e.script_path.empty() || !e.script_enabled) continue;
            if (editor_mode && !e.script_run_in_editor) continue;
            script_uids.push_back(ensure_entity_guid(e));
        }

        bool any_script_moved = false;
        for (u64 uid : script_uids) {
            const int idx = find_entity_for_script(uid, {});
            if (idx < 0) continue;
            auto& e0 = entities[static_cast<usize>(idx)];
            if (e0.script_path.empty() || !e0.script_enabled) continue;
            const std::filesystem::path abs_script = resolve_script_path(e0.script_path);
            nova::scripting::ScriptEntityState st{};
            st.entity_uid = uid;
            st.name = e0.name;
            st.tag = e0.tag;
            st.position = e0.position;
            st.rotation_deg = e0.rotation_deg;
            st.scale = e0.scale;
            st.visible = e0.visible;
            st.health = e0.smart->health;
            st.max_health = e0.smart->max_health;
            st.light_intensity = e0.light->intensity;
            st.light_range = e0.light->range;
            st.light_color = e0.light->color;

            if (script_engine_.tick_entity(st, abs_script, cam_pos, sinp, safe_dt, script_time_sec_, true)) {
                const int idx_after = find_entity_for_script(uid, {});
                if (idx_after >= 0) {
                    auto& e = entities[static_cast<usize>(idx_after)];
                    if (math::length(st.position - e.position) > 1e-4f ||
                        math::length(st.rotation_deg - e.rotation_deg) > 1e-3f ||
                        math::length(st.scale - e.scale) > 1e-4f) {
                        any_script_moved = true;
                    }
                    e.position = st.position;
                    e.rotation_deg = st.rotation_deg;
                    e.scale = st.scale;
                    e.visible = st.visible;
                    e.tag = st.tag;
                    e.smart->health = st.health;
                    e.smart->max_health = st.max_health;
                    e.light->intensity = st.light_intensity;
                    e.light->range = st.light_range;
                    e.light->color = st.light_color;
                }
            }
        }
        if (any_script_moved) {
            world.invalidate_shadows();
        }
        if (!pending_script_destroy_uids_.empty()) {
            const auto to_kill = std::move(pending_script_destroy_uids_);
            pending_script_destroy_uids_.clear();
            for (u64 duid : to_kill) {
                script_engine_.remove_entity(duid);
                const int di = find_entity_for_script(duid, {});
                if (di >= 0) delete_entity(di, world);
            }
        }
        if (!pending_script_load_scene_.empty()) {
            const std::string req_sc = std::move(pending_script_load_scene_);
            pending_script_load_scene_.clear();
            // Phase H.1: same path as the LoadLevel graph command - runs at the Play loop's safe point, keeps the
            // edited scene in editor Play and carries the level variables over.
            game_request_level(req_sc);
        }
        script_world_ptr_ = nullptr;
        script_input_ptr_ = nullptr;

        // ---- NOVA Auto-Rig Human PRO: Live Procedural QA Scenarios & Dirty-Only 3D Skeleton Sync!
        last_cam_pos_ = cam_pos;
        last_cam_target_ = cam_pos + cam_fwd;
        if (rig_studio_.initialized && (win_rig_studio_.open || rig_studio_.scene_spawned)) {
            if (rig_studio_.scenario != nova::rig::human::TestScenario::BindPose) {
                rig_studio_.anim_time += safe_dt * rig_studio_.anim_speed;
                rig_studio_.rig.evaluate_scenario(rig_studio_.scenario, rig_studio_.anim_time);
                rig_studio_.scene_dirty = true;
            }
            if (rig_studio_.scene_spawned && (rig_studio_.scene_dirty || rig_studio_.target_entity_guid != 0u)) {
                spawn_or_sync_3d_human_rig(world, rig_studio_.scene_origin, false);
                rig_studio_.scene_dirty = false;
            }
        }
    }


    // Zero-dependency 16-bit PCM WAV loader preserving TRUE STEREO (2-ch) or MONO (1-ch) 48kHz float AudioClip!
