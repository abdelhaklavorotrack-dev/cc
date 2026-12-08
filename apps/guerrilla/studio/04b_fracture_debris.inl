    // ---- NOVA ENGINEERING FRACTURE PIPELINE (Mega-Batched 1 Draw Call/Wall <-> Unified Jolt 5.2 World!) ----
    void reset_fracture_mega_meshes(renderer::WorldRenderer& world) {
        for (auto& pw : fracture_placed_) {
            if (pw.mega_mesh.id == 0u || pw.base_verts.empty()) continue;
            pw.world_verts = pw.base_verts;
            for (auto& v : pw.world_verts) {
                v.position = v.position + pw.position;
            }
            pw.piece_last_pos.assign(pw.piece_vert_offset.size(), pw.position);
            pw.piece_last_rot.assign(pw.piece_vert_offset.size(), pw.rotation);
            world.update_vertices(pw.mega_mesh, pw.world_verts);
        }
    }

    // Packs ALL pieces of a FractureAsset into ONE dynamic Mega-Mesh with 3D quantized-hash jagged Houdini concrete relief!
    void build_mega_fracture_mesh(renderer::WorldRenderer& world, PlacedFractureWall& pw,
                                  renderer::MaterialId mat_id, f32 jagged_amp, bool is_glass) {
        if (!pw.asset || pw.asset->pieces.empty()) return;
        const usize n_pieces = pw.asset->pieces.size();
        pw.mega_mat = mat_id;
        pw.is_glass = is_glass;
        pw.base_verts.clear();
        pw.piece_vert_offset.assign(n_pieces, 0u);
        pw.piece_vert_count.assign(n_pieces, 0u);
        pw.piece_last_pos.assign(n_pieces, pw.position);
        pw.piece_last_rot.assign(n_pieces, pw.rotation);

        usize total_v = 0u;
        for (const auto& pc : pw.asset->pieces) total_v += pc.render_vertices.size();
        if (total_v < 3u) return;
        pw.base_verts.reserve(total_v);

        auto hash3 = [](i32 x, i32 y, i32 z, u32 salt) noexcept -> f32 {
            u32 h = static_cast<u32>(x) * 374761393u ^ static_cast<u32>(y) * 668265263u ^
                    static_cast<u32>(z) * 2147483647u ^ salt;
            h = (h ^ (h >> 13u)) * 1274126177u;
            h ^= (h >> 16u);
            return static_cast<f32>(h & 0xFFFFu) * (1.0f / 65535.0f) * 2.0f - 1.0f;
        };

        for (usize pi = 0; pi < n_pieces; ++pi) {
            const auto& pc = pw.asset->pieces[pi];
            pw.piece_vert_offset[pi] = static_cast<u32>(pw.base_verts.size());
            pw.piece_vert_count[pi] = static_cast<u32>(pc.render_vertices.size());
            if (pc.render_vertices.size() < 3u) continue;
            const usize start_idx = pw.base_verts.size();
            for (usize vi = 0; vi < pc.render_vertices.size(); ++vi) {
                const auto& rv = pc.render_vertices[vi];
                renderer::Vertex v{};
                Vec3 pos = rv.position;
                if (rv.interior && jagged_amp > 1e-4f) {
                    // Quantized 3D spatial hash: shared interior vertices displace identically -> ZERO cracks/gaps!
                    const i32 qx = static_cast<i32>(std::floor(pos.x * 110.0f + 0.5f));
                    const i32 qy = static_cast<i32>(std::floor(pos.y * 110.0f + 0.5f));
                    const i32 qz = static_cast<i32>(std::floor(pos.z * 110.0f + 0.5f));
                    const Vec3 jitter{
                        hash3(qx, qy, qz, 0x1111u),
                        hash3(qx, qy, qz, 0x2222u),
                        hash3(qx, qy, qz, 0x3333u),
                    };
                    pos = pos + jitter * jagged_amp;
                }
                v.position = pos;
                v.normal = rv.normal;
                v.uv = rv.uv;
                v.tangent = rv.tangent;
                const f32 h = static_cast<f32>((static_cast<u32>(pi * 73u + vi * 19u) & 31u)) * (1.0f / 31.0f);
                const f32 tint = rv.interior ? (0.54f + 0.16f * h) : 1.0f;
                v.color = {tint, tint * (rv.interior ? 0.97f : 1.0f), tint * (rv.interior ? 0.93f : 1.0f), 12.0f};
                pw.base_verts.push_back(v);
            }
            // Recompute crisp flat-shaded normals for displaced interior triangles so sunlight catches jagged facets!
            if (jagged_amp > 1e-4f) {
                for (usize ti = start_idx; ti + 2u < pw.base_verts.size(); ti += 3u) {
                    if (!pc.render_vertices[ti - start_idx].interior) continue;
                    const Vec3& a = pw.base_verts[ti].position;
                    const Vec3& b = pw.base_verts[ti + 1u].position;
                    const Vec3& c = pw.base_verts[ti + 2u].position;
                    const Vec3 cr = math::cross(b - a, c - a);
                    if (math::length(cr) > 1e-7f) {
                        const Vec3 n = math::normalize(cr);
                        pw.base_verts[ti].normal = n;
                        pw.base_verts[ti + 1u].normal = n;
                        pw.base_verts[ti + 2u].normal = n;
                    }
                }
            }
        }

        pw.world_verts = pw.base_verts;
        for (auto& v : pw.world_verts) v.position = v.position + pw.position;
        renderer::MeshData md{};
        md.vertices = pw.world_verts;
        md.indices.resize(pw.world_verts.size());
        for (usize i = 0; i < md.indices.size(); ++i) md.indices[i] = static_cast<u32>(i);
        pw.mega_mesh = world.upload_dynamic(md);
    }

    void rebuild_fracture_runtime() {
        fracture_bridge_.reset();
        fracture_backend_.reset();
        fracture_sys_.clear();
        for (auto& pw : fracture_placed_) pw.runtime_id = physics::kInvalidFractureInstance;
        if (fracture_placed_.empty()) return;

        fracture_backend_ = rigid_world_.create_fracture_backend();
        if (!fracture_backend_) return;
        fracture_bridge_ = std::make_unique<physics::FractureBridge>(fracture_sys_, *fracture_backend_);
        for (auto& pw : fracture_placed_) {
            if (!pw.asset) continue;
            physics::FractureInstanceDesc d{};
            d.asset = pw.asset;
            d.position = pw.position;
            d.rotation = pw.rotation;
            d.anchor_to_ground = pw.anchor_to_ground;
            d.ground_y = pw.ground_y;
            d.anchor_tolerance = 0.06f;
            pw.runtime_id = fracture_sys_.add_instance(d);
        }
        fracture_bridge_->update();
        clear_houdini_fx();
    }

    bool bake_fracture_wall_custom(renderer::WorldRenderer& world, const std::string& label,
                                   physics::FracturePattern pattern, physics::FractureMaterialPreset preset,
                                   const Vec3& half_ext, u32 cells, const Vec3& wall_pos, f32 ground_y,
                                   bool anchor_to_ground, const Vec3* impact_local = nullptr) {
        const physics::ConvexMesh box = physics::make_box_mesh(half_ext, {0.0f, half_ext.y, 0.0f});
        physics::FractureParams fp{};
        fp.pattern = pattern;
        fp.cell_count = std::clamp(cells, 12u, 220u);
        fp.seed = 0x5EED5EEDull + static_cast<u64>(fracture_placed_.size() * 97u);
        // Fracture density follows the REAL hit when known (strikes), else the face centre.
        fp.impact_point = impact_local ? *impact_local : Vec3{0.0f, half_ext.y, half_ext.z};
        fp.impact_radius = 0.65f;
        fp.radial_rings = 4u;
        fp.radial_spokes = 12u;
        fp.radial_normal = {0.0f, 0.0f, 1.0f};
        fp.brick_size = {0.42f, 0.18f, 0.32f};
        fp.grain_axis = {0.0f, 1.0f, 0.0f};
        fp.grain_stretch = 4.5f;

        auto asset = std::make_shared<physics::FractureAsset>();
        std::string err;
        if (!physics::fracture({&box, 1}, fp, physics::fracture_material(preset), *asset, &err)) {
            toast("Fracture bake failed (" + label + "): " + err);
            return false;
        }

        const bool is_glass = (preset == physics::FractureMaterialPreset::Glass);
        renderer::PbrMaterial pm{};
        if (is_glass) {
            pm.base_color_factor = {0.72f, 0.88f, 0.96f, 1.0f};
            pm.roughness = 0.08f; pm.transmission_factor = 0.85f; pm.ior = 1.52f; pm.alpha_blend = true;
        } else if (preset == physics::FractureMaterialPreset::Brick) {
            pm.base_color_factor = {0.68f, 0.30f, 0.22f, 1.0f}; pm.roughness = 0.86f;
        } else if (preset == physics::FractureMaterialPreset::Wood) {
            pm.base_color_factor = {0.64f, 0.46f, 0.28f, 1.0f}; pm.roughness = 0.78f;
        } else {
            pm.base_color_factor = {0.76f, 0.72f, 0.64f, 1.0f}; pm.roughness = 0.86f;
        }
        const renderer::MaterialId mat_id = world.add_material(pm);

        PlacedFractureWall pw{};
        pw.asset = asset;
        pw.position = wall_pos;
        pw.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        pw.ground_y = ground_y;
        pw.half_extents = half_ext;
        pw.anchor_to_ground = anchor_to_ground;
        const f32 jagged = is_glass ? 0.0f : (preset == physics::FractureMaterialPreset::Brick ? 0.008f : 0.016f);
        build_mega_fracture_mesh(world, pw, mat_id, jagged, is_glass);
        fracture_placed_.push_back(std::move(pw));
        return true;
    }

    void spawn_engineered_fracture_wall(renderer::WorldRenderer& world, const Vec3& origin) {
        const f32 base_y = ground_height_at(origin.x, origin.z);
        const bool is_glass = (fracture_ui_pattern_ == physics::FracturePattern::Radial);
        const bool is_brick = (fracture_ui_pattern_ == physics::FracturePattern::Brick);
        const bool is_wood  = (fracture_ui_pattern_ == physics::FracturePattern::Splinter);
        const auto preset = is_glass ? physics::FractureMaterialPreset::Glass
                          : is_brick ? physics::FractureMaterialPreset::Brick
                          : is_wood  ? physics::FractureMaterialPreset::Wood
                                     : physics::FractureMaterialPreset::Concrete;
        const Vec3 half_ext = is_glass ? Vec3{1.5f, 1.2f, 0.04f}
                            : is_wood  ? Vec3{1.4f, 1.2f, 0.08f}
                                       : Vec3{1.8f, 1.35f, 0.16f};
        const auto t0 = std::chrono::steady_clock::now();
        const std::string lbl = std::format("NFrac_W{}", fracture_placed_.size() + 1);
        if (!bake_fracture_wall_custom(world, lbl, fracture_ui_pattern_, preset, half_ext,
                                       static_cast<u32>(fracture_ui_cells_), {origin.x, base_y, origin.z}, base_y, true)) {
            return;
        }
        const f32 bake_ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const auto& asset = fracture_placed_.back().asset;
        physics_world_dirty_ = true;
        scene_dirty = true;
        world.invalidate_shadows();
        toast(std::format("Baked {} pieces, {} bonds in {:.1f} ms! Press PLAY [F5] or DETONATE ({:.1f} kg TNT)!",
                          asset->pieces.size(), asset->bonds.size(), bake_ms, fracture_ui_tnt_kg_));
    }

    void detonate_at_aim(renderer::WorldRenderer& world, const Vec3& cam_pos, const Vec3& cam_fwd) {
        const Vec3 dir = math::normalize(cam_fwd);
        Vec3 blast_pos = cam_pos + dir * 7.5f;
        f32 best_t = 35.0f;
        for (const auto& pw : fracture_placed_) {
            const Vec3 c = pw.position + Vec3{0.0f, pw.half_extents.y, 0.0f};
            const Vec3 oc = c - cam_pos;
            const f32 t = math::dot(oc, dir);
            if (t > 0.5f && t < best_t) {
                const Vec3 closest = cam_pos + dir * t;
                const f32 dist = math::length(closest - c);
                if (dist <= std::max({pw.half_extents.x, pw.half_extents.y, 1.5f}) + 0.8f) {
                    best_t = t;
                    blast_pos = closest;
                }
            }
        }
        detonate_fracture_blast(world, blast_pos);
    }

    // ---- HOUDINI-GRADE HIGH-OPTIMIZED MICRO-DEBRIS (1 Draw Call) + VOLUMETRIC BILLOWING DUST ----
    [[nodiscard]] f32 houdini_rand01() noexcept {
        u64 x = houdini_rng_;
        x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
        houdini_rng_ = x;
        return static_cast<f32>((x * 2685821657736338717ull) >> 40) * (1.0f / 16777216.0f);
    }
    [[nodiscard]] f32 houdini_range(f32 lo, f32 hi) noexcept { return lo + (hi - lo) * houdini_rand01(); }

    void ensure_houdini_chips_mesh(renderer::WorldRenderer& world) {
        if (houdini_chips_mesh_.id != 0u) return;
        renderer::PbrMaterial cm{};
        cm.base_color_factor = {0.74f, 0.72f, 0.69f, 1.0f};
        cm.roughness = 0.90f;
        cm.metallic = 0.0f;
        houdini_chips_mat_ = world.add_material(cm);

        const u32 total_v = kMaxHoudiniChips * 12u; // 4 flat-shaded faces * 3 verts per jagged tetrahedron
        renderer::MeshData md{};
        md.vertices.resize(total_v);
        md.indices.resize(total_v);
        for (u32 i = 0; i < total_v; ++i) {
            md.vertices[i].position = {0.0f, -100.0f, 0.0f};
            md.vertices[i].normal = {0.0f, 1.0f, 0.0f};
            md.vertices[i].color = {0.72f, 0.70f, 0.67f, 12.0f};
            md.indices[i] = i;
        }
        houdini_chips_verts_ = md.vertices;
        houdini_chips_mesh_ = world.upload_dynamic(md);
    }

    void spawn_houdini_chip(const Vec3& pos, const Vec3& vel, f32 scale, const Vec3& tint) noexcept {
        HoudiniChip& c = houdini_chips_[houdini_chip_cursor_];
        houdini_chip_cursor_ = (houdini_chip_cursor_ + 1u) % kMaxHoudiniChips;
        c.pos = pos;
        c.vel = vel;
        c.axis = math::normalize(Vec3{houdini_range(-1, 1), houdini_range(-1, 1), houdini_range(-1, 1)} + Vec3{0.01f, 0.02f, 0.01f});
        c.angle = houdini_range(0.0f, 6.283f);
        c.ang_vel = houdini_range(4.0f, 18.0f);
        c.scale = scale;
        c.tint = tint;
        c.age = 0.0f;
        c.life = houdini_range(9.0f, 16.0f);
        c.active = true;
        c.settled = false;
    }

    void spawn_houdini_dust(const Vec3& pos, const Vec3& vel, f32 r0, f32 r1, f32 life, f32 opacity,
                            const Vec3& tint, f32 kind = 0.0f) noexcept {
        // Zero-overdraw spatial deduplication: merge into nearby active billow instead of stacking quads!
        if (kind < 0.5f) {
            for (auto& existing : houdini_dust_) {
                if (!existing.active || existing.kind >= 0.5f) continue;
                const Vec3 d = existing.pos - pos;
                if (d.x * d.x + d.y * d.y + d.z * d.z < 0.90f) {
                    existing.r1 = std::min(std::max(existing.r1, r1), 2.6f);
                    existing.opacity = std::min(existing.opacity + opacity * 0.25f, 0.72f);
                    existing.age = std::min(existing.age, existing.life * 0.25f);
                    return;
                }
            }
        }
        HoudiniDust& d = houdini_dust_[houdini_dust_cursor_];
        houdini_dust_cursor_ = (houdini_dust_cursor_ + 1u) % kMaxHoudiniDust;
        d.pos = pos;
        d.vel = vel;
        d.r0 = r0;
        d.r1 = std::min(r1, 2.8f);
        d.age = 0.0f;
        d.life = life;
        d.opacity = opacity;
        d.seed = houdini_range(0.0f, 100.0f);
        d.kind = kind;
        d.tint = tint;
        d.active = true;
    }

    void emit_houdini_crack_burst(const Vec3& pos, f32 area, f32 energy, const Vec3& tint = {0.72f, 0.71f, 0.68f}) noexcept {
        const u32 n_chips = std::clamp(static_cast<u32>(2.0f + area * 14.0f), 2u, 7u);
        const f32 spd_boost = std::clamp(std::sqrt(std::max(energy, 1.0f)) * 0.14f, 1.2f, 6.5f);
        for (u32 i = 0; i < n_chips; ++i) {
            const Vec3 jitter{houdini_range(-0.14f, 0.14f), houdini_range(-0.10f, 0.10f), houdini_range(-0.14f, 0.14f)};
            const Vec3 v{houdini_range(-1.0f, 1.0f) * spd_boost,
                         houdini_range(0.2f, 1.35f) * spd_boost,
                         houdini_range(-1.0f, 1.0f) * spd_boost};
            const f32 shade = houdini_range(0.76f, 1.05f);
            spawn_houdini_chip(pos + jitter, v, houdini_range(0.022f, 0.095f), tint * shade);
        }
        const u32 n_dust = (area > 0.04f) ? 2u : 1u;
        for (u32 i = 0; i < n_dust; ++i) {
            const Vec3 v{houdini_range(-0.9f, 0.9f), houdini_range(0.25f, 1.15f), houdini_range(-0.9f, 0.9f)};
            spawn_houdini_dust(pos + Vec3{houdini_range(-0.12f, 0.12f), houdini_range(-0.08f, 0.12f), houdini_range(-0.12f, 0.12f)},
                               v, houdini_range(0.20f, 0.36f), houdini_range(1.15f, 2.15f),
                               houdini_range(2.2f, 4.4f), houdini_range(0.32f, 0.52f), tint);
        }
    }

    void emit_houdini_blast_plume(const Vec3& center, f32 blast_mpa) noexcept {
        const f32 scale = std::clamp(blast_mpa / 40.0f, 0.45f, 2.0f);
        const Vec3 dust_tint{0.72f, 0.71f, 0.68f};
        for (u32 i = 0; i < 64u; ++i) {
            const Vec3 dir = math::normalize(Vec3{houdini_range(-1, 1), houdini_range(0.05f, 1.15f), houdini_range(-1, 1)} + Vec3{0.01f, 0.1f, 0.01f});
            const f32 spd = houdini_range(4.0f, 15.5f) * std::sqrt(scale);
            spawn_houdini_chip(center + dir * houdini_range(0.05f, 0.65f), dir * spd,
                               houdini_range(0.025f, 0.11f), dust_tint * houdini_range(0.70f, 1.05f));
        }
        for (u32 i = 0; i < 28u; ++i) {
            const f32 ang = houdini_range(0.0f, 6.283f);
            const f32 rad_spd = houdini_range(1.2f, 5.8f) * std::sqrt(scale);
            const Vec3 v{std::cos(ang) * rad_spd, houdini_range(0.35f, 3.2f) * std::sqrt(scale), std::sin(ang) * rad_spd};
            spawn_houdini_dust(center + Vec3{std::cos(ang) * 0.35f, houdini_range(-0.2f, 0.5f), std::sin(ang) * 0.35f},
                               v, houdini_range(0.45f, 0.85f) * scale, houdini_range(2.2f, 4.2f) * scale,
                               houdini_range(3.0f, 5.8f), houdini_range(0.42f, 0.68f), dust_tint, 0.0f);
        }
        // Expanding pyroclastic ground skirt shockwave ring (kind = 1.0f)
        spawn_houdini_dust({center.x, std::max(ground_height_at(center.x, center.z) + 0.15f, center.y * 0.25f), center.z},
                           {0.0f, 0.15f, 0.0f}, 0.8f * scale, 5.2f * scale, 2.2f, 0.48f, dust_tint, 1.0f);
    }

    void emit_houdini_ground_slam(const Vec3& pos, f32 strength) noexcept {
        const Vec3 dust_tint{0.70f, 0.69f, 0.66f};
        const u32 n_puffs = std::clamp(static_cast<u32>(3.0f + strength * 2.5f), 3u, 8u);
        for (u32 i = 0; i < n_puffs; ++i) {
            const f32 ang = houdini_range(0.0f, 6.283f);
            const f32 spd = houdini_range(1.2f, 3.8f);
            spawn_houdini_dust({pos.x + std::cos(ang) * 0.25f, pos.y + 0.18f, pos.z + std::sin(ang) * 0.25f},
                               {std::cos(ang) * spd, houdini_range(0.15f, 0.95f), std::sin(ang) * spd},
                               0.35f, houdini_range(1.8f, 3.2f), houdini_range(2.6f, 4.8f),
                               houdini_range(0.36f, 0.56f), dust_tint, 0.0f);
        }
        for (u32 i = 0; i < 6u; ++i) {
            const f32 ang = houdini_range(0.0f, 6.283f);
            const f32 spd = houdini_range(1.5f, 5.5f);
            spawn_houdini_chip({pos.x, pos.y + 0.10f, pos.z},
                               {std::cos(ang) * spd, houdini_range(1.0f, 4.2f), std::sin(ang) * spd},
                               houdini_range(0.025f, 0.085f), dust_tint * houdini_range(0.75f, 1.0f));
        }
    }

    [[nodiscard]] bool houdini_fx_any_active() const noexcept {
        for (const auto& c : houdini_chips_) if (c.active) return true;
        for (const auto& d : houdini_dust_) if (d.active) return true;
        return false;
    }

    void step_houdini_fx(renderer::WorldRenderer& world, f32 dt) {
        u32 active_d = 0u;
        const Vec3 wind_vel{0.45f, 0.18f, 0.22f};
        for (auto& d : houdini_dust_) {
            if (!d.active) continue;
            d.age += dt;
            if (d.age >= d.life) { d.active = false; continue; }
            const f32 drag = std::exp(-1.55f * dt);
            d.vel = d.vel * drag + wind_vel * (0.35f * dt);
            d.pos = d.pos + d.vel * dt;
            const f32 gy = ground_height_at(d.pos.x, d.pos.z) + 0.12f;
            if (d.pos.y < gy) { d.pos.y = gy; d.vel.y = std::max(0.0f, d.vel.y); }
            ++active_d;
        }
        houdini_active_dust_ = active_d;

        u32 active_c = 0u;
        bool any_chip_dirty = false;
        for (auto& c : houdini_chips_) {
            if (!c.active) continue;
            c.age += dt;
            if (c.age >= c.life) { c.active = false; any_chip_dirty = true; continue; }
            ++active_c;
            if (c.settled) continue;
            any_chip_dirty = true;
            c.vel.y += rigid_world_.config().gravity.y * dt;
            c.pos = c.pos + c.vel * dt;
            c.angle += c.ang_vel * dt;
            const f32 gy = ground_height_at(c.pos.x, c.pos.z) + c.scale * 0.45f;
            if (c.pos.y <= gy) {
                c.pos.y = gy;
                if (std::abs(c.vel.y) > 0.85f) {
                    c.vel.y = -c.vel.y * 0.24f;
                    c.vel.x *= 0.62f;
                    c.vel.z *= 0.62f;
                    c.ang_vel *= 0.55f;
                } else {
                    c.vel = {0.0f, 0.0f, 0.0f};
                    c.ang_vel = 0.0f;
                    c.settled = true;
                }
            }
        }
        const bool was_active = (houdini_active_chips_ > 0u);
        houdini_active_chips_ = active_c;
        if (!any_chip_dirty && (active_c == 0u) == !was_active) return;

        ensure_houdini_chips_mesh(world);
        // Jagged angular concrete chip base tetrahedron vertices (unit scale)
        static constexpr Vec3 kTet[4] = {
            { 0.00f,  0.88f,  0.00f},
            {-0.85f, -0.42f,  0.58f},
            { 0.92f, -0.35f,  0.34f},
            {-0.12f, -0.48f, -0.94f},
        };
        static constexpr u32 kFaces[4][3] = {{0, 1, 2}, {0, 2, 3}, {0, 3, 1}, {1, 3, 2}};
        for (u32 ci = 0; ci < kMaxHoudiniChips; ++ci) {
            const HoudiniChip& c = houdini_chips_[ci];
            const u32 base_v = ci * 12u;
            if (!c.active) {
                for (u32 k = 0; k < 12u; ++k) houdini_chips_verts_[base_v + k].position = {0.0f, -100.0f, 0.0f};
                continue;
            }
            const f32 fade = (c.age > c.life - 1.5f) ? std::clamp((c.life - c.age) / 1.5f, 0.0f, 1.0f) : 1.0f;
            const f32 s = c.scale * fade;
            const Mat4 R = math::rotate(c.axis, c.angle);
            Vec3 wv[4];
            for (int v = 0; v < 4; ++v) {
                const Vec3 p = kTet[v] * s;
                wv[v] = c.pos + Vec3{
                    R.m[0][0] * p.x + R.m[1][0] * p.y + R.m[2][0] * p.z,
                    R.m[0][1] * p.x + R.m[1][1] * p.y + R.m[2][1] * p.z,
                    R.m[0][2] * p.x + R.m[1][2] * p.y + R.m[2][2] * p.z,
                };
            }
            for (u32 f = 0; f < 4u; ++f) {
                const Vec3 a = wv[kFaces[f][0]];
                const Vec3 b = wv[kFaces[f][1]];
                const Vec3 d = wv[kFaces[f][2]];
                const Vec3 n = math::normalize(math::cross(b - a, d - a));
                const Vec4 col{c.tint.x, c.tint.y, c.tint.z, 12.0f};
                for (u32 k = 0; k < 3u; ++k) {
                    renderer::Vertex& ov = houdini_chips_verts_[base_v + f * 3u + k];
                    ov.position = (k == 0) ? a : ((k == 1) ? b : d);
                    ov.normal = n;
                    ov.color = col;
                }
            }
        }
        world.update_vertices(houdini_chips_mesh_, houdini_chips_verts_);
    }

    void emit_houdini_dust_to(std::vector<renderer::WorldSettings::VolumetricParticle>& out) const {
        if ((editor_mode && !physics_sim_in_editor_) || houdini_active_dust_ == 0u) return;
        for (const auto& d : houdini_dust_) {
            if (!d.active) continue;
            const f32 t = std::clamp(d.age / std::max(d.life, 0.01f), 0.0f, 1.0f);
            const f32 fade_in = std::min(t * 7.0f, 1.0f);
            const f32 fade_out = (1.0f - t) * (1.0f - t);
            renderer::WorldSettings::VolumetricParticle vp{};
            vp.position = d.pos;
            vp.radius = d.r0 + (d.r1 - d.r0) * std::sqrt(t);
            vp.color = {d.tint.x, d.tint.y, d.tint.z, d.opacity * fade_in * fade_out};
            vp.heat = 0.0f; // Pure cool Houdini concrete dust!
            vp.age = t;
            vp.seed = d.seed;
            vp.kind = d.kind;
            out.push_back(vp);
        }
    }

    void push_houdini_debris_draw(std::vector<renderer::WorldDrawItem>& items) const {
        // 1 draw call per Mega-Batched Fracture Wall / Houdini Tower (6 draws total instead of 1,578!)
        for (const auto& pw : fracture_placed_) {
            if (pw.mega_mesh.id == 0u) continue;
            renderer::WorldDrawItem di{};
            di.mesh = pw.mega_mesh;
            di.material = pw.mega_mat;
            di.transform = Mat4::identity();
            di.casts_shadow = !pw.is_glass;
            di.two_sided = pw.is_glass;
            items.push_back(di);
        }
        // 1 draw call for up to 1,024 tumbling concrete micro-chips (0.00ms when idle!)
        if ((editor_mode && !physics_sim_in_editor_) || houdini_active_chips_ == 0u || houdini_chips_mesh_.id == 0u) return;
        renderer::WorldDrawItem di{};
        di.mesh = houdini_chips_mesh_;
        di.material = houdini_chips_mat_;
        di.transform = Mat4::identity();
        di.casts_shadow = false;
        items.push_back(di);
    }

    // Play-Mode AK-47 gunfire raycast directly against Mega-Batched Fracture Walls & 4-Story Houdini Tower!
    bool shoot_fracture_walls(const Vec3& origin, const Vec3& dir, f32 max_dist, Vec3& out_hit) {
        if (fracture_placed_.empty()) return false;
        if (!fracture_bridge_) rebuild_rigid_body_world();
        if (!fracture_bridge_) return false;
        const Vec3 ndir = math::normalize(dir);
        f32 best_t = max_dist;
        physics::FractureClusterId best_cid = physics::kInvalidFractureCluster;
        for (const auto& pw : fracture_placed_) {
            if (pw.runtime_id == physics::kInvalidFractureInstance || !pw.asset) continue;
            for (const auto cid : fracture_sys_.clusters_of(pw.runtime_id)) {
                const auto* cl = fracture_sys_.cluster(cid);
                if (!cl) continue;
                const Vec3 com = fracture_sys_.cluster_world_com(cid);
                const Vec3 oc = com - origin;
                const f32 t = math::dot(oc, ndir);
                if (t <= 0.1f || t >= best_t) continue;
                const f32 r = std::clamp(std::cbrt(std::max(cl->mass_kg, 1.0f)) * 0.22f, 0.22f, 2.2f);
                const Vec3 closest = origin + ndir * t;
                if (math::length(closest - com) <= r) {
                    best_t = t;
                    best_cid = cid;
                    out_hit = closest;
                }
            }
        }
        if (best_cid == physics::kInvalidFractureCluster) return false;
        // 7.62x39 mm (AK-47) ~2.0 kJ: crater model -> chips concrete, shatters glass; no fake blast.
        fracture_sys_.apply_ballistic_impact(best_cid, out_hit, ndir, 2000.0f);
        fracture_bridge_->update();
        emit_houdini_crack_burst(out_hit, 0.09f, 2000.0f);
        play_spatial_ping(out_hit, 0.96f);
        return true;
    }

    // ---- HOUDINI 4-STORY CONCRETE DEMOLITION TOWER (Multi-Part Window Cutouts + Structural Gravity Collapse!) ----
    void spawn_houdini_demolition_tower(renderer::WorldRenderer& world, const Vec3& origin, bool silent = false) {
        const f32 base_y = ground_height_at(origin.x, origin.z);
        constexpr int kStories = 4;
        constexpr f32 kStoryH = 2.25f;
        constexpr f32 kSlabH = 0.24f;
        constexpr f32 kW = 4.4f;
        constexpr f32 kT = 0.28f;
        constexpr f32 kHalfW = kW * 0.5f;
        constexpr f32 kWinH = 1.18f;
        constexpr f32 kSillH = 0.42f;
        constexpr f32 kPierW = 0.88f;

        std::vector<physics::ConvexMesh> parts;
        parts.reserve(72u);
        auto add_part = [&](const Vec3& center, const Vec3& half_ext) {
            parts.push_back(physics::make_box_mesh(half_ext, center));
        };

        for (int s = 0; s < kStories; ++s) {
            const f32 y0 = static_cast<f32>(s) * kStoryH;
            const f32 win_y0 = y0 + kSillH;
            const f32 win_y1 = win_y0 + kWinH;
            const f32 head_h = (y0 + kStoryH - kSlabH) - win_y1;

            // Front (+Z) & Back (-Z) facades with 2 rectangular window openings per story!
            for (int side : {-1, 1}) {
                const f32 z = static_cast<f32>(side) * (kHalfW - kT * 0.5f);
                // Bottom sill band
                add_part({0.0f, y0 + kSillH * 0.5f, z}, {kHalfW, kSillH * 0.5f, kT * 0.5f});
                // Left corner pier, center mullion, right corner pier
                add_part({-kHalfW + kPierW * 0.5f, win_y0 + kWinH * 0.5f, z}, {kPierW * 0.5f, kWinH * 0.5f, kT * 0.5f});
                add_part({0.0f,                     win_y0 + kWinH * 0.5f, z}, {0.34f,         kWinH * 0.5f, kT * 0.5f});
                add_part({ kHalfW - kPierW * 0.5f, win_y0 + kWinH * 0.5f, z}, {kPierW * 0.5f, kWinH * 0.5f, kT * 0.5f});
                // Upper header spandrel beam
                if (head_h > 0.05f) {
                    add_part({0.0f, win_y1 + head_h * 0.5f, z}, {kHalfW, head_h * 0.5f, kT * 0.5f});
                }
            }
            // Left (-X) & Right (+X) facades with 2 rectangular window openings per story!
            const f32 inner_span = kHalfW - kT;
            for (int side : {-1, 1}) {
                const f32 x = static_cast<f32>(side) * (kHalfW - kT * 0.5f);
                add_part({x, y0 + kSillH * 0.5f, 0.0f}, {kT * 0.5f, kSillH * 0.5f, inner_span});
                add_part({x, win_y0 + kWinH * 0.5f, -inner_span + 0.34f}, {kT * 0.5f, kWinH * 0.5f, 0.34f});
                add_part({x, win_y0 + kWinH * 0.5f,  0.0f},               {kT * 0.5f, kWinH * 0.5f, 0.34f});
                add_part({x, win_y0 + kWinH * 0.5f,  inner_span - 0.34f}, {kT * 0.5f, kWinH * 0.5f, 0.34f});
                if (head_h > 0.05f) {
                    add_part({x, win_y1 + head_h * 0.5f, 0.0f}, {kT * 0.5f, head_h * 0.5f, inner_span});
                }
            }
            // Floor / Roof Concrete Slab tying all 4 walls together!
            add_part({0.0f, y0 + kStoryH - kSlabH * 0.5f, 0.0f}, {kHalfW, kSlabH * 0.5f, kHalfW});
        }

        physics::FractureParams fp{};
        fp.pattern = physics::FracturePattern::Clustered;
        fp.cell_count = 220u; // Dense Houdini Voronoi shards across piers, spandrels, and floor slabs!
        fp.seed = 0x400D1000ull + static_cast<u64>(fracture_placed_.size() * 131u);
        fp.impact_point = {-1.2f, 1.8f, kHalfW};
        fp.impact_radius = 2.6f;

        // Reinforced architectural concrete: 100% stable under self-weight, collapses dramatically when blasted or struck!
        auto cmat = physics::fracture_material(physics::FractureMaterialPreset::Concrete);
        cmat.tensile_strength *= 1.35f;
        cmat.fracture_energy *= 1.15f;

        auto asset = std::make_shared<physics::FractureAsset>();
        std::string err;
        const auto t0 = std::chrono::steady_clock::now();
        if (!physics::fracture(parts, fp, cmat, *asset, &err)) {
            toast("Tower bake failed: " + err);
            return;
        }
        const f32 bake_ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();

        renderer::PbrMaterial pm{};
        pm.base_color_factor = {0.79f, 0.78f, 0.76f, 1.0f}; // Crisp Houdini light-grey clay/concrete!
        pm.roughness = 0.88f;
        pm.metallic = 0.0f;
        const renderer::MaterialId mat_id = world.add_material(pm);

        PlacedFractureWall pw{};
        pw.asset = asset;
        pw.position = {origin.x, base_y, origin.z};
        pw.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        pw.ground_y = base_y;
        pw.half_extents = {kHalfW, kStories * kStoryH * 0.5f, kHalfW};
        pw.anchor_to_ground = true;
        build_mega_fracture_mesh(world, pw, mat_id, 0.020f, false); // 1 Draw Call + 2cm 3D jagged chipped concrete interior!
        fracture_placed_.push_back(std::move(pw));

        physics_world_dirty_ = true;
        scene_dirty = true;
        world.invalidate_shadows();
        if (!silent) {
            toast(std::format("4-storey tower baked ({} pieces, 1 Draw Call in {:.1f} ms)! Press [F5] PLAY -> [X] Blast Base!",
                              asset->pieces.size(), bake_ms));
        }
    }

    void reset_fracture_arena_play(renderer::WorldRenderer& world) {
        if (!fracture_arena_active_) return;
        clear_houdini_fx();
        if (!play_snapshot_.empty()) {
            entities = play_snapshot_;
        }
        rebuild_rigid_body_world();
        reset_fracture_mega_meshes(world);
        world.invalidate_shadows();
        toast("HOUDINI FRACTURE ARENA RESET — All Bays & 4-Story Tower Restored Intact!");
    }

    void detonate_fracture_blast(renderer::WorldRenderer& world, const Vec3& center) {
        if (!physics_sim_in_editor_ && editor_mode) start_editor_physics_sim();
        else if (physics_world_dirty_) rebuild_rigid_body_world();
        if (fracture_bridge_) {
            // Kinney-Graham TNT blast: breaks bonds AND gives the debris its blast momentum.
            fracture_sys_.apply_explosion(center, fracture_ui_tnt_kg_);
            fracture_bridge_->update();
        }
        emit_houdini_blast_plume(center, fracture_ui_tnt_kg_ * 8.0f);
        // Loose props only (fracture debris already got its physical impulse above).
        const u32 pushed = rigid_world_.apply_explosion(center, 8.5f * std::cbrt(fracture_ui_tnt_kg_ / 5.0f),
                                                        fracture_ui_tnt_kg_ * 120.0f, 0.34f, false);
        play_spatial_ping(center, 0.68f);
        world.invalidate_shadows();
        toast(std::format("DETONATED {:.1f} kg TNT! Clusters: {} | Broken Bonds: {} | Pushed: {}",
                          fracture_ui_tnt_kg_, fracture_sys_.stats().clusters,
                          fracture_sys_.stats().broken_bonds, pushed));
    }

    void smart_auto_fit_entity_collider(CraftEntity& e) {
        const physics::PhysicsMaterial mat = physics::material_from_preset(e.phys.material);
        physics::AutoFitResult fit{};
        if (e.poly_mesh && e.poly_mesh->vertices.size() >= 4) {
            std::vector<Vec3> scaled_pts;
            scaled_pts.reserve(e.poly_mesh->vertices.size());
            for (const Vec3& p : e.poly_mesh->vertices) {
                scaled_pts.push_back({p.x * e.scale.x, p.y * e.scale.y, p.z * e.scale.z});
            }
            fit = physics::auto_fit_collider_from_points(scaled_pts, mat);
        } else {
            const Vec3 he_world{
                e.half_extents.x * std::abs(e.scale.x),
                e.half_extents.y * std::abs(e.scale.y),
                e.half_extents.z * std::abs(e.scale.z),
            };
            const bool sphere_hint = (e.name.find("Sphere") != std::string::npos ||
                                      e.name.find("Ball") != std::string::npos ||
                                      e.name.find("Orb") != std::string::npos);
            fit = physics::auto_fit_collider_from_bounds(he_world, e.local_center, sphere_hint, mat);
        }
        e.has_collider = true;
        e.phys.shape = fit.shape.type;
        e.phys.mass = fit.recommended_mass;
        e.phys.friction = mat.dynamic_friction;
        e.phys.restitution = mat.restitution;
        physics_world_dirty_ = true;
        scene_dirty = true;
        toast(std::format("{} -> {:.1f} kg ({})", fit.reason, fit.recommended_mass,
                          physics::material_preset_name(e.phys.material)));
    }

    void start_editor_physics_sim() {
        if (physics_sim_in_editor_) return;
        editor_sim_snapshot_ = entities;
        trim_components_of(editor_sim_snapshot_);
        rebuild_rigid_body_world();
        physics_sim_in_editor_ = true;
        show_collider_debug = true;
        toast("LIVE PHYSICS SIM ACTIVE (Click BAKE POSE to keep or RESET to restore)");
    }

    void stop_editor_physics_sim(renderer::WorldRenderer& world, bool bake_pose) {
        if (!physics_sim_in_editor_) return;
        physics_sim_in_editor_ = false;
        if (!bake_pose && !editor_sim_snapshot_.empty()) {
            entities = editor_sim_snapshot_;
            if (selected >= static_cast<int>(entities.size())) selected = static_cast<int>(entities.size()) - 1;
            toast("Physics simulation reset to initial transforms");
        } else if (bake_pose) {
            scene_dirty = true;
            toast("BAKED RESTING POSE! Simulated transforms saved to scene.");
        }
        editor_sim_snapshot_.clear();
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
        physics_scale_dirty_pending_ = false;
        for (auto& e : entities) e.phys.body_id = physics::kInvalidBody;
        world.invalidate_shadows();
        world.invalidate_contact_ao();
    }

    void spawn_physics_stack_demo(renderer::WorldRenderer& world, const Vec3& origin) {
        if (m_crate_.id == 0u || m_phys_sphere_.id == 0u) return;
        const f32 base_y = ground_height_at(origin.x, origin.z);
        // 3-tier pyramid of Light Wood Crates (12 kg each -> visibly knocked flying by heavy steel!)
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3 - row; ++col) {
                CraftEntity e{};
                e.name = std::format("WoodCrate_12kg_R{}C{}", row + 1, col + 1);
                e.mesh = m_crate_;
                e.material = mat_wood_crate_;
                e.position = {origin.x + (static_cast<f32>(col) - static_cast<f32>(2 - row) * 0.5f) * 0.90f,
                              base_y + 0.02f + static_cast<f32>(row) * 0.87f,
                              origin.z};
                e.scale = {1.0f, 1.0f, 1.0f};
                e.local_center = {0.0f, 0.425f, 0.0f};
                e.half_extents = {0.425f, 0.425f, 0.425f};
                e.has_collider = true;
                e.phys.body_type = physics::BodyType::Dynamic;
                e.phys.shape = physics::ShapeType::Box;
                e.phys.material = physics::PhysicsMaterialPreset::Wood;
                e.phys.mass = 12.0f;
                e.phys.friction = 0.48f;
                e.phys.restitution = 0.16f;
                entities.push_back(std::move(e));
            }
        }
        // Heavy Steel Wrecking Ball (180 kg) dropped from 6.5m high -> watch real 9.81 m/s^2 gravity accelerate & crush crates!
        {
            CraftEntity ball{};
            ball.name = "SteelBall_180kg";
            ball.mesh = m_phys_sphere_;
            ball.material = mat_steel_ball_;
            ball.position = {origin.x + 0.14f, base_y + 6.5f, origin.z + 0.08f};
            ball.scale = {0.95f, 0.95f, 0.95f};
            ball.local_center = {0.0f, 0.0f, 0.0f};
            ball.half_extents = {0.5f, 0.5f, 0.5f};
            ball.has_collider = true;
            ball.phys.body_type = physics::BodyType::Dynamic;
            ball.phys.shape = physics::ShapeType::Sphere;
            ball.phys.material = physics::PhysicsMaterialPreset::Steel;
            ball.phys.mass = 180.0f;
            ball.phys.friction = 0.30f;
            ball.phys.restitution = 0.25f;
            entities.push_back(std::move(ball));
        }
        // 2 Light Super-Bouncy Rubber Balls (2 kg each) dropped beside the tower to contrast weight & bounce!
        for (int b = 0; b < 2; ++b) {
            CraftEntity rb{};
            rb.name = std::format("RubberBall_2kg_{}", b + 1);
            rb.mesh = m_phys_sphere_;
            rb.material = mat_rubber_ball_;
            rb.position = {origin.x + (b == 0 ? -2.1f : 2.1f), base_y + 4.8f + static_cast<f32>(b) * 0.9f, origin.z};
            rb.scale = {0.58f, 0.58f, 0.58f};
            rb.local_center = {0.0f, 0.0f, 0.0f};
            rb.half_extents = {0.5f, 0.5f, 0.5f};
            rb.has_collider = true;
            rb.phys.body_type = physics::BodyType::Dynamic;
            rb.phys.shape = physics::ShapeType::Sphere;
            rb.phys.material = physics::PhysicsMaterialPreset::Rubber;
            rb.phys.mass = 2.0f;
            rb.phys.friction = 0.78f;
            rb.phys.restitution = 0.84f;
            entities.push_back(std::move(rb));
        }

        selected = static_cast<int>(entities.size()) - 3;
        physics_world_dirty_ = true;
        scene_dirty = true;
        world.invalidate_shadows();
        toast("Placed Weight Demo (180kg Steel + 12kg Wood + 2kg Rubber). Press PLAY [F5] to simulate!");
    }

    // ---- 2-STORY ARCHITECTURAL VORONOI FRACTURE BUILDING + 350kg WRECKING BALL (Jolt ConvexHullShape!) ----
    void spawn_fracture_building_demo(renderer::WorldRenderer& world, const Vec3& origin) {
        if (m_phys_sphere_.id == 0u) return;
        const f32 base_y = ground_height_at(origin.x, origin.z);

        // Clean architectural concrete frame material + warm beige plaster wall material
        renderer::PbrMaterial conc_m{};
        conc_m.base_color_factor = {0.58f, 0.60f, 0.63f, 1.0f};
        conc_m.metallic = 0.0f;
        conc_m.roughness = 0.84f;
        const renderer::MaterialId mat_conc = world.add_material(conc_m);

        renderer::PbrMaterial plaster_m{};
        plaster_m.base_color_factor = {0.78f, 0.72f, 0.60f, 1.0f};
        plaster_m.metallic = 0.0f;
        plaster_m.roughness = 0.78f;
        const renderer::MaterialId mat_plaster = world.add_material(plaster_m);

        auto add_static_block = [&](const std::string& name, const Vec3& center, const Vec3& size) {
            renderer::MeshData md = renderer::make_cube(1.0f);
            for (auto& v : md.vertices) {
                v.position.x *= size.x;
                v.position.y *= size.y;
                v.position.z *= size.z;
                v.color = {1.0f, 1.0f, 1.0f, 12.0f};
            }
            CraftEntity e{};
            e.name = name;
            e.mesh = world.upload(md);
            e.material = mat_conc;
            e.position = center;
            e.scale = {1.0f, 1.0f, 1.0f};
            e.local_center = {0.0f, 0.0f, 0.0f};
            e.half_extents = size * 0.5f;
            e.has_collider = true;
            e.phys.body_type = physics::BodyType::Static;
            e.phys.shape = physics::ShapeType::Box;
            e.phys.material = physics::PhysicsMaterialPreset::Concrete;
            entities.push_back(std::move(e));
        };

        // Frame dimensions: 2 bays wide (6.6m), 2 stories tall (6.2m), 3.6m deep
        constexpr f32 kColW = 0.45f;
        constexpr f32 kFloorH = 2.85f;
        constexpr f32 kSlabH = 0.34f;
        constexpr f32 kBayW = 2.85f;
        constexpr f32 kDepth = 3.4f;
        const f32 xs[3] = {origin.x - kBayW - kColW * 0.5f, origin.x, origin.x + kBayW + kColW * 0.5f};
        const f32 zs[2] = {origin.z - kDepth * 0.5f, origin.z + kDepth * 0.5f};

        // 3 Horizontal Concrete Slabs (Ground Floor, 2nd Floor, Roof)
        const f32 total_w = kBayW * 2.0f + kColW * 3.0f + 0.10f;
        for (int s = 0; s < 3; ++s) {
            const f32 sy = base_y + kSlabH * 0.5f + static_cast<f32>(s) * (kFloorH + kSlabH);
            add_static_block(std::format("Frame_Slab_{}", s), {origin.x, sy, origin.z}, {total_w, kSlabH, kDepth + kColW});
        }
        // 6 Concrete Columns (3 front, 3 back) spanning both stories
        const f32 col_h = 2.0f * (kFloorH + kSlabH);
        const f32 col_y = base_y + col_h * 0.5f;
        for (int ci = 0; ci < 3; ++ci) {
            for (int zi = 0; zi < 2; ++zi) {
                add_static_block(std::format("Frame_Col_{}_{}", ci, zi), {xs[ci], col_y, zs[zi]}, {kColW, col_h, kColW});
            }
        }

        // Fill the 4 front wall bays with REAL 3D Voronoi-Fractured ConvexHull Shards in Jolt!
        const f32 panel_w = kBayW - 0.04f;
        const f32 panel_h = kFloorH - 0.04f;
        const f32 panel_d = 0.28f;
        const f32 front_z = origin.z + kDepth * 0.5f;

        for (int floor_i = 0; floor_i < 2; ++floor_i) {
            for (int bay_i = 0; bay_i < 2; ++bay_i) {
                const f32 px = (bay_i == 0) ? (origin.x - kBayW * 0.5f - kColW * 0.25f)
                                            : (origin.x + kBayW * 0.5f + kColW * 0.25f);
                const f32 py = base_y + kSlabH + panel_h * 0.5f + static_cast<f32>(floor_i) * (kFloorH + kSlabH);

                const physics::ConvexMesh panel_box = physics::make_box_mesh({panel_w * 0.5f, panel_h * 0.5f, panel_d * 0.5f});
                physics::FractureParams fp{};
                fp.pattern = physics::FracturePattern::Clustered;
                fp.cell_count = 16u;
                fp.impact_point = {0.25f, -0.15f, 0.0f};
                fp.impact_radius = 0.95f;
                fp.seed = 0x5EED1000ull + static_cast<u64>(floor_i * 7 + bay_i * 31);
                physics::FractureAsset asset;
                if (!physics::fracture({&panel_box, 1}, fp, physics::fracture_material(physics::FractureMaterialPreset::Concrete), asset)) {
                    continue;
                }

                for (usize si = 0; si < asset.pieces.size(); ++si) {
                    const auto& piece = asset.pieces[si];
                    if (piece.vertices.size() < 4 || piece.render_vertices.empty()) continue;
                    const Vec3 com = piece.mass.center_of_mass;
                    renderer::MeshData md{};
                    md.vertices.reserve(piece.render_vertices.size());
                    md.indices.reserve(piece.render_vertices.size());
                    for (usize vi = 0; vi < piece.render_vertices.size(); ++vi) {
                        const auto& rv = piece.render_vertices[vi];
                        renderer::Vertex v{};
                        v.position = rv.position - com;
                        v.normal = rv.normal;
                        v.color = {0.72f, 0.70f, 0.66f, 12.0f};
                        v.uv = rv.uv;
                        v.tangent = rv.tangent;
                        md.vertices.push_back(v);
                        md.indices.push_back(static_cast<u32>(vi));
                    }
                    const Vec3 pext = (piece.bounds_max - piece.bounds_min) * 0.5f;
                    CraftEntity e{};
                    e.name = std::format("VoronoiWall_F{}B{}_S{}", floor_i + 1, bay_i + 1, si);
                    e.mesh = world.upload(md);
                    e.material = mat_plaster;
                    e.position = {px + com.x, py + com.y, front_z + com.z};
                    e.scale = {1.0f, 1.0f, 1.0f};
                    e.local_center = {0.0f, 0.0f, 0.0f};
                    e.half_extents = {std::max(pext.x, 0.02f), std::max(pext.y, 0.02f), std::max(pext.z, 0.02f)};
                    e.has_collider = true;
                    e.phys.body_type = physics::BodyType::Dynamic;
                    e.phys.shape = physics::ShapeType::ConvexHull;
                    e.phys.material = physics::PhysicsMaterialPreset::Concrete;
                    e.phys.mass = std::clamp(static_cast<f32>(piece.mass.volume) * 1850.0f, 6.0f, 85.0f);
                    e.phys.friction = 0.62f;
                    e.phys.restitution = 0.14f;
                    e.phys.start_sleeping = true; // Rock-solid intact wall until struck!
                    e.phys.hull_points.reserve(piece.vertices.size());
                    for (const auto& hv : piece.vertices) {
                        e.phys.hull_points.push_back(hv - com);
                    }
                    entities.push_back(std::move(e));
                }
            }
        }

        selected = static_cast<int>(entities.size()) - 1;
        physics_world_dirty_ = true;
        scene_dirty = true;
        world.invalidate_shadows();
        toast("Placed Voronoi Fracture Building! Press PLAY [F5], then [G] to Throw Wrecking Ball (Shift+G: Heavy) or LMB Shoot!");
    }

    void launch_physics_ball(renderer::WorldRenderer& world, const Vec3& cam_pos, const Vec3& cam_fwd,
                             bool heavy_steel, bool super_heavy = false) {
        if (m_phys_sphere_.id == 0u) return;
        const Vec3 dir = math::normalize(cam_fwd);
        CraftEntity ball{};
        ball.name = super_heavy ? "WreckingBall_350kg" : (heavy_steel ? "SteelBall_140kg" : "RubberBall_2kg");
        ball.mesh = m_phys_sphere_;
        ball.material = (heavy_steel || super_heavy) ? mat_steel_ball_ : mat_rubber_ball_;
        ball.position = cam_pos + dir * 1.55f;
        ball.scale = super_heavy ? Vec3{1.05f, 1.05f, 1.05f} : (heavy_steel ? Vec3{0.78f, 0.78f, 0.78f} : Vec3{0.52f, 0.52f, 0.52f});
        ball.local_center = {0.0f, 0.0f, 0.0f};
        ball.half_extents = {0.5f, 0.5f, 0.5f};
        ball.has_collider = true;
        ball.phys.body_type = physics::BodyType::Dynamic;
        ball.phys.shape = physics::ShapeType::Sphere;
        ball.phys.material = (heavy_steel || super_heavy) ? physics::PhysicsMaterialPreset::Steel : physics::PhysicsMaterialPreset::Rubber;
        ball.phys.mass = super_heavy ? 350.0f : (heavy_steel ? 140.0f : 2.0f);
        ball.phys.friction = (heavy_steel || super_heavy) ? 0.28f : 0.82f;
        ball.phys.restitution = (heavy_steel || super_heavy) ? 0.22f : 0.86f;
        entities.push_back(std::move(ball));

        const usize idx = entities.size() - 1u;
        if (editor_mode && !physics_sim_in_editor_) {
            start_editor_physics_sim();
        } else {
            physics::RigidBodyDesc d{};
            d.type = physics::BodyType::Dynamic;
            d.shape = build_entity_collision_shape(entities[idx]);
            d.material = physics::material_from_preset(entities[idx].phys.material);
            d.material.dynamic_friction = entities[idx].phys.friction;
            d.material.restitution = entities[idx].phys.restitution;
            d.position = entities[idx].position;
            d.mass = entities[idx].phys.mass;
            d.enable_ccd = true;
            d.filter.layer = physics::kLayerDynamic;
            d.user_tag = static_cast<u64>(idx);
            entities[idx].phys.body_id = rigid_world_.create_body(d);
        }
        if (entities[idx].phys.body_id != physics::kInvalidBody) {
            const f32 speed = super_heavy ? 24.0f : (heavy_steel ? 18.0f : 20.0f);
            const Vec3 v_launch = dir * speed + Vec3{0.0f, 1.8f, 0.0f};
            rigid_world_.apply_impulse(entities[idx].phys.body_id, v_launch * entities[idx].phys.mass);
        }
        play_spatial_ping(entities[idx].position, super_heavy ? 0.55f : (heavy_steel ? 0.68f : 1.38f));
        world.invalidate_shadows();
        toast(super_heavy ? "Launched 350 kg Wrecking Ball (24 m/s)!"
                          : (heavy_steel ? "Launched 140 kg Steel Ball (18 m/s)!" : "Launched 2 kg Bouncy Rubber Ball (20 m/s)!"));
    }

    // Called from Play Mode AK-47 gunfire: hits Dynamic Rigid Bodies & Engineered Fracture Walls with true momentum + stress!
    bool apply_bullet_impulse_to_rigid_body(int entity_idx, const Vec3& hit_point, const Vec3& bullet_dir, f32 impulse_ns = 115.0f) {
        if (entity_idx < 0 || entity_idx >= static_cast<int>(entities.size())) return false;
        auto& e = entities[static_cast<usize>(entity_idx)];
        if (e.fracture_asset_slot != ~0u && e.fracture_asset_slot < fracture_placed_.size()) {
            if (!fracture_bridge_) rebuild_rigid_body_world();
            if (fracture_bridge_) {
                const auto inst_id = fracture_placed_[e.fracture_asset_slot].runtime_id;
                const auto cid = fracture_sys_.cluster_of_piece(inst_id, e.fracture_piece_idx);
                if (cid != physics::kInvalidFractureCluster) {
                    fracture_sys_.apply_ballistic_impact(cid, hit_point, bullet_dir, 2000.0f); // 7.62x39 ~2 kJ
                }
                fracture_bridge_->update();
                emit_houdini_crack_burst(hit_point, 0.09f, 2000.0f);
                play_spatial_ping(hit_point, 0.96f);
                return true;
            }
        }
        if (e.phys.body_type != physics::BodyType::Dynamic) return false;
        if (e.phys.body_id == physics::kInvalidBody) rebuild_rigid_body_world();
        if (e.phys.body_id == physics::kInvalidBody) return false;
        const Vec3 r_off = hit_point - e.world_center();
        rigid_world_.apply_impulse(e.phys.body_id, math::normalize(bullet_dir) * impulse_ns + Vec3{0.0f, impulse_ns * 0.22f, 0.0f}, r_off);
        return true;
    }

    // Called from Play Mode player movement: lets the player physically shove/kick dynamic bodies!
    void push_rigid_bodies_by_player(const Vec3& feet_pos, const Vec3& player_vel) {
        if (editor_mode) return;
        const f32 speed = std::sqrt(player_vel.x * player_vel.x + player_vel.z * player_vel.z);
        if (speed < 0.25f) return;
        const Vec3 chest = feet_pos + Vec3{0.0f, 0.78f, 0.0f};
        const auto hits = rigid_world_.overlap_sphere(chest, 0.75f, physics::kLayerDynamic);
        for (const physics::BodyId bid : hits) {
            const auto* b = rigid_world_.get_body(bid);
            if (!b || !b->is_movable()) continue;
            Vec3 push_dir = (b->position - chest);
            push_dir.y = 0.12f;
            const f32 d = math::length(push_dir);
            if (d > 1e-4f) push_dir = push_dir * (1.0f / d);
            // Smooth player-shoulder push (feels light on 2-15kg props, heavy & resistive on 180kg steel!)
            const f32 push_j = std::min(b->mass * 0.55f, 48.0f) * std::clamp(speed * 0.25f, 0.2f, 1.5f);
            rigid_world_.apply_impulse(bid, push_dir * push_j);
        }
    }

    void enable_smart_city_complex_collision(const renderer::WorldRenderer& world) {
        rigid_world_renderer_ = &world;
        u32 enabled_count = 0u;
        u32 total_proxy_tris = 0u;
        for (auto& e : entities) {
            if (!e.has_collider || e.phys.body_type != physics::BodyType::Static) continue;
            if (e.kind != EntityKind::Mesh && e.kind != EntityKind::Terrain) continue;
            const renderer::WorldRenderer::CollisionMeshProxy* cp = e.vgeo.valid()
                ? world.vgeo_collision_proxy(e.vgeo)
                : world.mesh_collision_proxy(e.mesh);
            // Smart filter: only enable Complex BVH on non-trivial meshes (>= 24 tris); keep simple cubes as ultra-fast Box!
            if (cp && (cp->indices.size() / 3u) >= 24u) {
                e.use_complex_collision = true;
                ++enabled_count;
                total_proxy_tris += static_cast<u32>(cp->indices.size() / 3u);
            }
        }
        physics_world_dirty_ = true;
        scene_dirty = true;
        toast(std::format("Smart Complex Collision enabled on {} static city meshes ({} proxy tris, shared BVH)!",
                          enabled_count, total_proxy_tris));
    }

    // Fast downward Jolt BVH raycast for Complex Collision floors, bridges & stairs under the player's feet!
    [[nodiscard]] f32 complex_ground_height_at(f32 x, f32 z, f32 cur_foot_y) const {
        f32 best_y = ground_height_at(x, z);
        if (editor_mode || rigid_world_.bodies().empty()) return best_y;
        const f32 probe_y = cur_foot_y + 0.75f;
        const auto hit = rigid_world_.raycast({x, probe_y, z}, {0.0f, -1.0f, 0.0f}, 4.5f, physics::kLayerStatic, true);
        if (hit && hit->normal.y >= 0.55f && hit->point.y <= cur_foot_y + 0.55f) {
            best_y = std::max(best_y, hit->point.y);
        }
        return best_y;
    }

