    // ---- ADVANCED RIGID BODY & COLLISION WORLD SYNC + SMART DEVELOPER TOOLS ----
    // ---- GPU cloth bridge: the active cloth runs entirely on the GPU (cloth.slang) and writes its own mesh.
    bool cloth_gpu_enabled_ = false;
    u64 cloth_gpu_guid_ = 0;          // cloth entity currently bound on the GPU
    usize cloth_gpu_pin_sig_ = 0;     // pinned-set signature: a change rebinds (new inverse masses)
    bool cloth_gpu_rebind_ = false;   // Reset Cloth / settings that change topology
    Mat4 cloth_frame_delta_ = Mat4::identity();
    bool cloth_frame_moved_ = false;
    f32 cloth_ground_local_ = -1.0e5f;
    Vec3 cloth_gpu_gust_vel_{0.0f, 0.0f, 0.0f};
    f32 cloth_gpu_gust_timer_ = 0.0f;

    bool step_cloth_on_gpu(renderer::WorldRenderer& world, CraftEntity& e, f32 dt,
                           const Vec3& local_gravity, const Vec3& local_wind,
                           const std::vector<physics::ClothSphereCollider>& spheres,
                           const std::vector<physics::ClothBoxCollider>& boxes,
                           const std::vector<physics::ClothCylinderCollider>& cylinders,
                           const std::vector<physics::ClothCapsuleCollider>& capsules) {
        const u64 guid = ensure_entity_guid(e);
        if (cloth_gpu_guid_ != 0u && cloth_gpu_guid_ != guid) return false; // one GPU cloth at a time
        const auto& pos = cloth_sim_.positions();
        const auto& pins = cloth_sim_.pinned_nodes();
        const auto& cc = cloth_sim_.config();
        if (pos.size() != static_cast<usize>(cc.columns) * cc.rows || pins.size() != pos.size()) return false;
        usize sig = pos.size() * 1315423911u;
        for (usize i = 0; i < pins.size(); ++i) if (pins[i]) sig = sig * 31u + i;
        if (cloth_gpu_guid_ != guid || !world.cloth_gpu_active() || world.cloth_gpu_mesh().id != e.mesh.id ||
            sig != cloth_gpu_pin_sig_ || cloth_gpu_rebind_) {
            renderer::ClothGpuGridDesc gd;
            gd.columns = cc.columns;
            gd.rows = cc.rows;
            gd.spacing = cc.spacing;
            gd.rest = pos;
            gd.pinned = pins;
            const renderer::ClothGpuTopology topo = renderer::build_cloth_gpu_topology(gd);
            std::vector<Vec4> pm(pos.size());
            for (usize i = 0; i < pos.size(); ++i) pm[i] = {pos[i].x, pos[i].y, pos[i].z, pins[i] ? 0.0f : 1.0f};
            if (!world.cloth_gpu_bind(e.mesh, topo, pm)) {
                cloth_gpu_enabled_ = false;
                toast("GPU cloth unavailable for this mesh - back to CPU solver");
                return false;
            }
            cloth_gpu_guid_ = guid;
            cloth_gpu_pin_sig_ = sig;
            cloth_gpu_rebind_ = false;
        }
        renderer::ClothFrameParams fp;
        fp.dt = dt;
        fp.substeps = cc.solver_iterations >= 20u ? 16u : 12u;
        fp.patch_iterations = cc.solver_iterations >= 20u ? 3u : 2u; // 2+ sweeps: stiff, no jelly between patches
        fp.stretch_damping = std::max(cc.stretch_damping, 0.18f);
        fp.gravity = local_gravity;
        // CPU wind is a normalised direction x strength. Below the CPU's standby threshold there is NO wind (a
        // constant wind on a free sheet with no turbulence makes it flutter in place = the "vibration").
        fp.wind = cc.wind_strength < 0.05f ? Vec3{0.0f, 0.0f, 0.0f} : local_wind * cc.wind_strength * 6.0f;
        if (cloth_gpu_gust_timer_ > 0.0f) {
            cloth_gpu_gust_timer_ = std::max(0.0f, cloth_gpu_gust_timer_ - dt);
            fp.wind = fp.wind + cloth_gpu_gust_vel_ * 3.5f;
        }
        fp.aero_k = cc.air_drag * 0.35f;
        fp.damping = cc.damping;
        fp.ground_y = cloth_ground_local_;
        fp.margin = cc.collision_margin;
        fp.spacing = cc.spacing;
        fp.friction = cc.friction;
        fp.carry = cloth_frame_moved_;
        fp.carry_delta = cloth_frame_delta_;
        std::vector<renderer::ClothGpuCollider> cols;
        for (const auto& s : spheres) cols.push_back(renderer::make_cloth_gpu_sphere(s.center, s.radius));
        for (const auto& b : boxes) {
            if (b.oriented) cols.push_back(renderer::make_cloth_gpu_box(b.center, b.half_extents, b.axis_x, b.axis_y));
            else cols.push_back(renderer::make_cloth_gpu_box((b.min_bounds + b.max_bounds) * 0.5f,
                                                             (b.max_bounds - b.min_bounds) * 0.5f, {1, 0, 0}, {0, 1, 0}));
        }
        for (const auto& c : cylinders) cols.push_back(renderer::make_cloth_gpu_cylinder(c.center, c.axis, c.radius, c.half_height));
        for (const auto& cap : capsules) {
            const Vec3 ab = cap.b - cap.a;
            const f32 len = math::length(ab);
            const Vec3 ax = len > 1e-4f ? ab * (1.0f / len) : Vec3{0.0f, 1.0f, 0.0f};
            cols.push_back(renderer::make_cloth_gpu_cylinder((cap.a + cap.b) * 0.5f, ax, cap.radius, len * 0.5f + cap.radius * 0.65f));
        }
        // pin targets = the CPU sim's pinned node positions (pin handles move them there)
        std::vector<Vec4> anchors(pos.size());
        for (usize i = 0; i < pos.size(); ++i) anchors[i] = {pos[i].x, pos[i].y, pos[i].z, 0.0f};
        world.cloth_gpu_set_frame(fp, cols, anchors);
        cloth_step_ms_ = 0.0f;
        return true;
    }

    // ---- Cloth collider shape detection: 0 box, 1 sphere, 2 cylinder (local Y). Measured from the mesh vertices:
    // every vertex equidistant from the centre = sphere; every off-cap vertex at the same distance from the
    // local Y axis = cylinder. Cached per mesh (and poly vertex count) so it costs nothing per frame.
    std::unordered_map<Mat4*, int> cloth_unused_;
    std::unordered_map<u64, Mat4> cloth_prev_model_;
    bool cloth_reset_pending_ = false;
    mutable std::unordered_map<u64, u8> cloth_shape_cache_;
    [[nodiscard]] u8 cloth_shape_of(const CraftEntity& o) const {
        if (o.phys.shape == physics::ShapeType::Sphere) return 1u;
        const std::vector<Vec3>* verts = nullptr;
        std::vector<Vec3> tmp;
        u64 key = 0;
        if (o.poly_mesh.has_value()) {
            verts = &o.poly_mesh->vertices;
            key = 0xC000000000000000ull ^ (static_cast<u64>(o.mesh.id) << 20) ^ static_cast<u64>(o.poly_mesh->vertices.size());
        } else if (o.mesh.id != 0u && rigid_world_renderer_) {
            key = 0xD000000000000000ull ^ static_cast<u64>(o.mesh.id);
            if (const auto it = cloth_shape_cache_.find(key); it != cloth_shape_cache_.end()) return it->second;
            if (const auto* px = rigid_world_renderer_->mesh_collision_proxy(o.mesh)) { tmp = px->positions; verts = &tmp; }
        }
        if (key) if (const auto it = cloth_shape_cache_.find(key); it != cloth_shape_cache_.end()) return it->second;
        u8 res = 0u;
        if (verts && verts->size() >= 12) {
            Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
            for (const Vec3& v : *verts) { lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
                                           hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)}; }
            const Vec3 c = (lo + hi) * 0.5f;
            f32 smin = 1e30f, smax = 0.0f, cmin = 1e30f, cmax = 0.0f;
            const f32 rxz = 0.5f * std::max(hi.x - lo.x, hi.z - lo.z);
            for (const Vec3& v : *verts) {
                const Vec3 d = v - c;
                const f32 s = math::length(d);
                smin = std::min(smin, s); smax = std::max(smax, s);
                const f32 r = std::sqrt(d.x * d.x + d.z * d.z);
                if (r > 0.15f * rxz) { cmin = std::min(cmin, r); cmax = std::max(cmax, r); } // skip cap centre points
            }
            if (smax > 1e-4f && smin > 0.93f * smax) res = 1u;
            else if (cmax > 1e-4f && cmin > 0.95f * cmax && std::abs((hi.x - lo.x) - (hi.z - lo.z)) < 0.08f * (hi.x - lo.x)) res = 2u;
        }
        if (key) cloth_shape_cache_[key] = res;
        return res;
    }

    // ---- GRAVITY SYSTEM & COLLISION SURFACE LOGIC ----
    void apply_world_gravity(bool wake_bodies = true) {
        auto cfg = rigid_world_.config();
        cfg.gravity = world_gravity_enabled_ ? world_gravity_vec_ : Vec3{0.0f, 0.0f, 0.0f};
        rigid_world_.set_config(cfg);
        if (wake_bodies) rigid_world_.wake_all();
    }

    [[nodiscard]] bool has_terrain_ground() const noexcept {
        if (!blank_scene) return true; // Village or Clay scene has native terrain heightfield
        for (const auto& e : entities) {
            if (e.visible && e.kind == EntityKind::Terrain) return true;
        }
        return false;
    }

    // Raycast downward onto the highest real Collision Surface / Static collider below an entity (for Drop to Surface!)
    void drop_entity_to_surface(int idx, renderer::WorldRenderer& world) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        auto& ent = entities[static_cast<usize>(idx)];
        const f32 bottom_off = (ent.local_center.y - ent.half_extents.y) * std::abs(ent.scale.y);
        const f32 start_bottom = ent.position.y + bottom_off;
        f32 best_y = -1e6f;
        bool hit = false;

        // 1. Check all visible solid Static / Plane / Mesh / GridBox surfaces directly beneath (exact local OBB ray!)
        const Vec3 ro{ent.position.x, std::max(ent.position.y, start_bottom) + 0.25f, ent.position.z};
        const Vec3 rd{0.0f, -1.0f, 0.0f};
        for (usize i = 0; i < entities.size(); ++i) {
            if (static_cast<int>(i) == idx) continue;
            const auto& o = entities[i];
            if (!o.visible || !o.has_collider) continue;
            if (o.kind == EntityKind::PointLight || o.kind == EntityKind::CineCamera ||
                o.kind == EntityKind::Water || o.kind == EntityKind::Cloth || o.kind == EntityKind::Terrain) continue;
            const Mat4 rot = o.rotation_matrix();
            Vec3 he{std::max(0.02f, o.half_extents.x * std::abs(o.scale.x)),
                    std::max(0.02f, o.half_extents.y * std::abs(o.scale.y)),
                    std::max(0.02f, o.half_extents.z * std::abs(o.scale.z))};
            Vec3 c = o.world_center();
            if (o.kind == EntityKind::Plane) {
                // Plane collision slab top sits at exact local y = 0, extending 0.50m downward along local -Y
                he.y = 0.25f;
                const Vec3 up_w{rot.m[1][0], rot.m[1][1], rot.m[1][2]};
                c = o.position - up_w * 0.25f;
            }
            const Vec3 d_w = ro - c;
            const f32 r_o[3] = {
                d_w.x * rot.m[0][0] + d_w.y * rot.m[0][1] + d_w.z * rot.m[0][2],
                d_w.x * rot.m[1][0] + d_w.y * rot.m[1][1] + d_w.z * rot.m[1][2],
                d_w.x * rot.m[2][0] + d_w.y * rot.m[2][1] + d_w.z * rot.m[2][2],
            };
            const f32 r_d[3] = {
                rd.x * rot.m[0][0] + rd.y * rot.m[0][1] + rd.z * rot.m[0][2],
                rd.x * rot.m[1][0] + rd.y * rot.m[1][1] + rd.z * rot.m[1][2],
                rd.x * rot.m[2][0] + rd.y * rot.m[2][1] + rd.z * rot.m[2][2],
            };
            const f32 h_e[3] = {he.x, he.y, he.z};
            f32 tn = -1e9f, tf = 1e9f;
            bool ok = true;
            for (int ax = 0; ax < 3; ++ax) {
                if (std::abs(r_d[ax]) < 1e-7f) {
                    if (r_o[ax] < -h_e[ax] || r_o[ax] > h_e[ax]) { ok = false; break; }
                } else {
                    const f32 inv = 1.0f / r_d[ax];
                    f32 t0 = (-h_e[ax] - r_o[ax]) * inv;
                    f32 t1 = ( h_e[ax] - r_o[ax]) * inv;
                    if (t0 > t1) std::swap(t0, t1);
                    tn = std::max(tn, t0);
                    tf = std::min(tf, t1);
                    if (tn > tf) { ok = false; break; }
                }
            }
            if (ok && tf >= 0.0f) {
                const f32 ht = tn >= 0.0f ? tn : tf;
                const f32 sy = ro.y - ht;
                if (sy <= ro.y + 0.01f && (!hit || sy > best_y)) {
                    best_y = sy;
                    hit = true;
                }
            }
        }
        // 2. Fallback to Terrain height if present (or y=0 if nothing below)
        if (has_terrain_ground()) {
            const f32 gy = ground_height_at(ent.position.x, ent.position.z);
            if (!hit || gy > best_y) { best_y = gy; hit = true; }
        }
        if (!hit) best_y = 0.0f;
        ent.position.y = best_y - bottom_off;
        if (ent.phys.body_id != physics::kInvalidBody) {
            rigid_world_.set_body_transform(ent.phys.body_id, ent.position, ent.orientation(), true);
        }
        physics_world_dirty_ = true;
        scene_dirty = true;
        world.invalidate_shadows();
        world.invalidate_contact_ao();
        toast(std::format("Snapped {} flush onto Collision Surface (y={:.2f} m)", ent.name, best_y));
    }

    // Auto collision: a STATIC imported / modelled mesh collides with its real triangles (doors, windows, arches,
    // stairs), not with its bounding box. Simple solid box walls keep exact solid JPH::BoxShape (so fast ragdoll
    // limbs or dynamic bodies can NEVER get trapped inside a hollow zero-thickness triangle shell!).
    bool auto_mesh_collision_ = true;
    [[nodiscard]] static bool is_solid_box_poly_mesh(const CraftEntity& e) noexcept {
        if (!e.poly_mesh.has_value()) return false;
        const auto& pm = *e.poly_mesh;
        if (pm.faces.size() != 6u || pm.vertices.size() != 8u || pm.subdivision_levels > 0u) return false;
        const Vec3 c = e.local_center;
        const Vec3 he = e.half_extents;
        const f32 tol = std::max(0.005f, std::max({he.x, he.y, he.z}) * 0.01f);
        for (const Vec3& v : pm.vertices) {
            if (std::abs(std::abs(v.x - c.x) - he.x) > tol ||
                std::abs(std::abs(v.y - c.y) - he.y) > tol ||
                std::abs(std::abs(v.z - c.z) - he.z) > tol) {
                return false;
            }
        }
        return true;
    }
    [[nodiscard]] bool uses_mesh_collision(const CraftEntity& e) const noexcept {
        if (e.kind == EntityKind::Plane) return false; // Planes use exact flush downward solid slab (zero tunneling!)
        if (e.vgeo.valid() && e.vgeo_collision_mask != ~0ull) return true; // Per-slice VGEO collider uses slice BVH!
        if (e.use_complex_collision) return true;
        if (!auto_mesh_collision_ || e.phys.body_type != physics::BodyType::Static) return false;
        if (e.kind != EntityKind::Mesh || e.phys.shape != physics::ShapeType::Box) return false;
        if (is_solid_box_poly_mesh(e)) return false; // Solid BoxShape for rectangular walls/pillars/blocks!
        return e.vgeo.valid() || !e.source_path.empty() || e.poly_mesh.has_value();
    }

    [[nodiscard]] physics::CollisionShape build_entity_collision_shape(const CraftEntity& e) const noexcept {
        // Dedicated Collision Surface (EntityKind::Plane):
        // Solid 0.50m thick downward slab whose top face sits at EXACT local y = 0.000m (zero floating gap, zero tunneling, full 3D tilt/ramp support!)
        if (e.kind == EntityKind::Plane) {
            const Vec3 he_slab{
                std::max(0.05f, e.half_extents.x * std::abs(e.scale.x)),
                0.25f,
                std::max(0.05f, e.half_extents.z * std::abs(e.scale.z)),
            };
            const Vec3 off_slab{
                e.local_center.x * e.scale.x,
                -0.25f,
                e.local_center.z * e.scale.z,
            };
            return physics::CollisionShape::make_box(he_slab, off_slab);
        }
        // Smart Complex Collision (Per-Triangle Jolt SIMD MeshShape BVH — shared & instanced across large cities!)
        if (uses_mesh_collision(e) && rigid_world_renderer_) {
            renderer::WorldRenderer::CollisionMeshProxy masked_proxy_storage;
            const renderer::WorldRenderer::CollisionMeshProxy* proxy = nullptr;
            u64 cache_key = 0u;
            if (e.vgeo.valid()) {
                if (e.vgeo_collision_mask == ~0ull) {
                    proxy = rigid_world_renderer_->vgeo_collision_proxy(e.vgeo);
                    cache_key = 0xA000000000000000ull | static_cast<u64>(e.vgeo.id);
                } else if (e.vgeo_collision_mask != 0ull &&
                           rigid_world_renderer_->build_vgeo_collision_proxy_for_mask(
                               e.vgeo, e.vgeo_collision_mask, masked_proxy_storage)) {
                    proxy = &masked_proxy_storage;
                    u64 h = 0xA500000000000000ull ^ (static_cast<u64>(e.vgeo.id) * 0x9E3779B97F4A7C15ull);
                    h ^= e.vgeo_collision_mask * 0xBF58476D1CE4E5B9ull;
                    h ^= (h >> 30);
                    cache_key = h ? h : 1ull;
                }
            } else if (e.mesh.id != 0u) {
                proxy = rigid_world_renderer_->mesh_collision_proxy(e.mesh);
                // Edited PolyMesh geometry can change in place while keeping the same MeshId -> bypass shared cache!
                cache_key = e.poly_mesh.has_value() ? 0ull : (0xB000000000000000ull | static_cast<u64>(e.mesh.id));
            }
            if (proxy && proxy->positions.size() >= 3 && proxy->indices.size() >= 3) {
                if (e.phys.body_type == physics::BodyType::Static) {
                    return physics::CollisionShape::make_triangle_mesh(
                        proxy->positions, proxy->indices, {0.0f, 0.0f, 0.0f}, e.scale, cache_key);
                }
                // Dynamic body with Complex toggle: fall back cleanly to scaled ConvexHull!
                std::vector<Vec3> scaled_pts;
                scaled_pts.reserve(proxy->positions.size());
                for (const Vec3& p : proxy->positions) {
                    scaled_pts.push_back({p.x * e.scale.x, p.y * e.scale.y, p.z * e.scale.z});
                }
                return physics::CollisionShape::make_convex_hull(scaled_pts);
            }
        }
        Vec3 he_world{
            std::max(0.02f, e.half_extents.x * std::abs(e.scale.x)),
            std::max(0.02f, e.half_extents.y * std::abs(e.scale.y)),
            std::max(0.02f, e.half_extents.z * std::abs(e.scale.z)),
        };
        Vec3 off_world{
            e.local_center.x * e.scale.x,
            e.local_center.y * e.scale.y,
            e.local_center.z * e.scale.z,
        };
        // Thin static flat sheets (e.g. PolyMesh planes): thicken downward so fast dynamic rigid bodies never tunnel!
        if (e.phys.body_type == physics::BodyType::Static && e.phys.shape == physics::ShapeType::Box &&
            e.half_extents.y * std::abs(e.scale.y) < 0.03f && std::max(he_world.x, he_world.z) >= 0.40f) {
            const f32 top_y = off_world.y + e.half_extents.y * std::abs(e.scale.y);
            he_world.y = 0.15f;
            off_world.y = top_y - 0.15f;
        }
        if (e.phys.shape == physics::ShapeType::Sphere) {
            return physics::CollisionShape::make_sphere(std::max({he_world.x, he_world.y, he_world.z}), off_world);
        }
        if (e.phys.shape == physics::ShapeType::Capsule) {
            const f32 r = std::max(0.02f, (he_world.x + he_world.z) * 0.5f);
            const f32 hh = std::max(0.0f, he_world.y - r);
            return physics::CollisionShape::make_capsule(r, hh, off_world);
        }
        if (e.phys.shape == physics::ShapeType::ConvexHull && e.phys.hull_points.size() >= 4) {
            std::vector<Vec3> scaled;
            scaled.reserve(e.phys.hull_points.size());
            for (const Vec3& p : e.phys.hull_points) {
                scaled.push_back({p.x * e.scale.x, p.y * e.scale.y, p.z * e.scale.z});
            }
            return physics::CollisionShape::make_convex_hull(scaled, off_world);
        }
        return physics::CollisionShape::make_box(he_world, off_world);
    }

    void rebuild_rigid_body_world() {
        // Preserve live linear/angular velocities of Dynamic bodies across mid-sim rebuilds (e.g. spawning/scaling a surface)!
        struct SavedBodyVel { Vec3 lin{}; Vec3 ang{}; };
        std::unordered_map<u64, SavedBodyVel> saved_vels;
        if (physics_sim_in_editor_ || !editor_mode) {
            for (const auto& e : entities) {
                if (e.guid == 0u || e.phys.body_id == physics::kInvalidBody ||
                    e.phys.body_type != physics::BodyType::Dynamic) continue;
                if (const auto* b = rigid_world_.get_body(e.phys.body_id)) {
                    saved_vels[e.guid] = {b->linear_velocity, b->angular_velocity};
                }
            }
        }
        ensure_entity_guids();

        // Safely tear down any live Jolt ActiveRagdolls BEFORE clearing rigid_world_ so zero dangling JPH::Ragdoll bodies survive!
        stop_pawn_ragdoll();
        for (auto& npc : ai_npcs_) {
            if (npc && npc->ragdoll) {
                npc->ragdoll.reset();
            }
        }
        fracture_bridge_.reset();
        fracture_backend_.reset();
        fracture_sys_.clear();
        jolt_buoyancy_.reset();
        rigid_world_.clear();
        apply_world_gravity(false);

        // Only build the 256m Jolt Terrain HeightField when a real Terrain / Village / Clay ground exists!
        // In Empty Levels (blank_scene with Planes/Boxes/Meshes), DO NOT create an invisible phantom y=0 floor —
        // let objects fall freely under gravity and collide ONLY with real oriented Collision Surfaces & Rigid Bodies!
        if (has_terrain_ground()) {
            rigid_world_.set_ground_height_callback([this](f32 x, f32 z) -> f32 {
                f32 h = ground_height_at(x, z);
                for (const auto& we : entities) {
                    if (!we.visible || we.kind != EntityKind::Water || !we.water_buoyancy_enabled) continue;
                    const f32 hx = std::max(1.0f, we.half_extents.x * std::abs(we.scale.x));
                    const f32 hz = std::max(1.0f, we.half_extents.z * std::abs(we.scale.z));
                    const Vec3 wc = we.world_center();
                    if (x >= wc.x - hx && x <= wc.x + hx && z >= wc.z - hz && z <= wc.z + hz) {
                        h = std::min(h, we.position.y - 6.0f);
                    }
                }
                return h;
            });
        } else {
            rigid_world_.set_ground_height_callback({});
        }

        for (usize i = 0; i < entities.size(); ++i) {
            auto& e = entities[i];
            const SavedBodyVel* sv = nullptr;
            if (e.phys.body_type == physics::BodyType::Dynamic) {
                if (const auto vit = saved_vels.find(e.guid); vit != saved_vels.end()) sv = &vit->second;
            }
            e.phys.body_id = create_entity_body(i, sv ? &sv->lin : nullptr, sv ? &sv->ang : nullptr);
        }
        register_buoyancy_bodies();
    }

    // One entity's Jolt body (rebuild_rigid_body_world, and actors spawned during Play). kInvalidBody when the
    // entity has no collider here. lin / ang: velocities to keep across a rebuild (Dynamic only).
    physics::BodyId create_entity_body(usize i, const Vec3* lin = nullptr, const Vec3* ang = nullptr) {
        auto& e = entities[i];
        {
            if (e.fracture_asset_slot != ~0u) return physics::kInvalidBody; // Managed by FractureBridge + JoltFractureBackend!
            if (!e.has_collider) return physics::kInvalidBody;
            if (e.vgeo.valid() && e.vgeo_collision_mask == 0ull) return physics::kInvalidBody;
            if (!e.visible && !render_controls.collide_when_hidden) return physics::kInvalidBody;
            if (e.kind == EntityKind::PointLight || e.kind == EntityKind::CineCamera ||
                e.kind == EntityKind::Water || e.kind == EntityKind::Cloth ||
                e.kind == EntityKind::Terrain || e.kind == EntityKind::PlayerPawn ||
                e.kind == EntityKind::RigidEmitter || e.kind == EntityKind::Disintegrator) {
                return physics::kInvalidBody;
            }
            physics::RigidBodyDesc d{};
            d.type = (e.kind == EntityKind::Plane && e.phys.body_type == physics::BodyType::Dynamic)
                   ? physics::BodyType::Dynamic : e.phys.body_type;
            d.shape = build_entity_collision_shape(e);
            d.material = physics::material_from_preset(e.phys.material);
            d.material.dynamic_friction = e.phys.friction;
            d.material.static_friction = std::min(1.0f, e.phys.friction + 0.08f);
            d.material.restitution = e.phys.restitution;
            d.position = e.position;
            d.rotation = e.orientation();
            d.mass = e.phys.mass;
            d.gravity_scale = e.phys.gravity_scale;
            d.is_trigger = e.phys.is_trigger;
            d.enable_ccd = e.phys.ccd;
            d.start_sleeping = e.phys.start_sleeping;
            d.lock_rotation_x = e.phys.lock_rot_xz;
            d.lock_rotation_z = e.phys.lock_rot_xz;
            if (e.phys.body_type == physics::BodyType::Dynamic && lin != nullptr && ang != nullptr) {
                d.linear_velocity = *lin;
                d.angular_velocity = *ang;
                d.start_sleeping = false;
            }
            d.filter.layer = e.phys.is_trigger ? physics::kLayerTrigger
                           : (e.phys.body_type == physics::BodyType::Static ? physics::kLayerStatic : physics::kLayerDynamic);
            d.user_tag = static_cast<u64>(i);
            return rigid_world_.create_body(d);
        }
    }

    // Register every entity with 1-Click Float on Water into JoltBuoyancy (exact Archimedes hydrostatics!)
    void register_buoyancy_bodies() {
        jolt_buoyancy_ = rigid_world_.create_buoyancy();
        if (jolt_buoyancy_) {
            for (const auto& e : entities) {
                if (!e.float_on_water || e.phys.body_id == physics::kInvalidBody) continue;
                if (e.phys.body_type != physics::BodyType::Dynamic) continue;
                const u32 raw_id = rigid_world_.jolt_body_raw_id(e.phys.body_id);
                if (raw_id == 0xFFFFFFFFu) continue;
                const Vec3 he{
                    std::max(0.03f, e.half_extents.x * std::abs(e.scale.x)),
                    std::max(0.03f, e.half_extents.y * std::abs(e.scale.y)),
                    std::max(0.03f, e.half_extents.z * std::abs(e.scale.z)),
                };
                physics::BuoyancyHull hull = physics::make_hull_from_box(he);
                const Vec3 off{e.local_center.x * e.scale.x, e.local_center.y * e.scale.y, e.local_center.z * e.scale.z};
                for (Vec3& v : hull.vertices) v = v + off;
                jolt_buoyancy_->add_body(JPH::BodyID(raw_id), std::move(hull));
            }
        }
        rebuild_fracture_runtime();
        reattach_rigid_emitters();
        physics_world_dirty_ = false;
    }

