    // ============================================================ NOVA STUDIO 1.0 — 3D VISUAL DEBUG OVERLAYS (PHASE 3)
    // FrostEd-style Filter v diagnostics: 3D Metric Grid, Collision Wireframes, Light Attenuation Spheres,
    // 3D Spatial Audio HRTF Zones, and Multi-Select Azure OBBs (clipped to main_viewport_rect, zero heap churn!).
    void draw_3d_debug_overlays(renderer::UiOverlay& ui, const renderer::Camera& cam, const Mat4& vp,
                                f32 m_x, f32 m_y, f32 m_w, f32 m_h, f32 sc) const {
        if (m_w < 8.0f || m_h < 8.0f) return;
        const bool any_overlay = show_collider_debug || show_light_debug ||
                                 show_audio_debug || (multi_selected_.size() > 1u) || (surface_contact_.timer > 0.0f);
        if (!any_overlay) return;

        ui.push_clip(m_x, m_y, m_w, m_h);

        const Vec3 cam_fwd = math::normalize(cam.target - cam.position);
        const f32 z_clip = std::max(cam.z_near + 0.05f, 0.12f);

        auto proj_pt = [&](const Vec3& p, Vec2& out) -> bool {
            const Vec4 clip = vp * Vec4{p.x, p.y, p.z, 1.0f};
            if (clip.w <= 0.05f) return false;
            const f32 inv_w = 1.0f / clip.w;
            out.x = m_x + (clip.x * inv_w * 0.5f + 0.5f) * m_w;
            out.y = m_y + (clip.y * inv_w * 0.5f + 0.5f) * m_h;
            return true;
        };

        // Exact near-plane clipped 3D segment renderer (never explodes when crossing behind camera!)
        auto line_3d = [&](Vec3 a, Vec3 b, f32 thickness, const Vec4& col) {
            const f32 da = math::dot(a - cam.position, cam_fwd) - z_clip;
            const f32 db = math::dot(b - cam.position, cam_fwd) - z_clip;
            if (da < 0.0f && db < 0.0f) return;
            if (da < 0.0f) {
                const f32 t = (-da) / std::max(db - da, 1e-5f);
                a = a + (b - a) * t;
            } else if (db < 0.0f) {
                const f32 t = (-db) / std::max(da - db, 1e-5f);
                b = b + (a - b) * t;
            }
            Vec2 pa{}, pb{};
            if (proj_pt(a, pa) && proj_pt(b, pb)) {
                ui.line(pa.x, pa.y, pb.x, pb.y, thickness, col);
            }
        };

        auto wire_obb = [&](const CraftEntity& e, const Vec4& col, f32 thickness) {
            static constexpr int kEdges[12][2] = {
                {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7}
            };
            const Mat4 M = e.model_matrix();
            Vec3 wpts[8];
            for (int ci = 0; ci < 8; ++ci) {
                const Vec3 lp{
                    e.local_center.x + ((ci & 1) ? e.half_extents.x : -e.half_extents.x),
                    e.local_center.y + ((ci & 2) ? e.half_extents.y : -e.half_extents.y),
                    e.local_center.z + ((ci & 4) ? e.half_extents.z : -e.half_extents.z),
                };
                const Vec4 wp = M * Vec4{lp.x, lp.y, lp.z, 1.0f};
                wpts[ci] = {wp.x, wp.y, wp.z};
            }
            for (const auto& ed : kEdges) {
                line_3d(wpts[ed[0]], wpts[ed[1]], thickness, col);
            }
        };

        auto wire_circle = [&](const Vec3& c, const Vec3& u, const Vec3& v, f32 r, const Vec4& col, f32 thick, int segs = 28) {
            Vec3 prev = c + u * r;
            for (int s = 1; s <= segs; ++s) {
                const f32 a = (static_cast<f32>(s) / static_cast<f32>(segs)) * 2.0f * math::kPi;
                const Vec3 cur = c + (u * std::cos(a) + v * std::sin(a)) * r;
                line_3d(prev, cur, thick, col);
                prev = cur;
            }
        };

        auto wire_sphere = [&](const Vec3& c, f32 r, const Vec4& col, f32 thick, int segs = 24) {
            wire_circle(c, {1, 0, 0}, {0, 0, 1}, r, col, thick, segs);
            wire_circle(c, {1, 0, 0}, {0, 1, 0}, r, {col.x, col.y, col.z, col.w * 0.65f}, thick * 0.9f, segs);
            wire_circle(c, {0, 0, 1}, {0, 1, 0}, r, {col.x, col.y, col.z, col.w * 0.65f}, thick * 0.9f, segs);
        };

        // ---- 1. SMART COLOR-CODED COLLISION WIREFRAMES & LIVE CONTACTS (Green=Awake, Blue=Sleep, Grey=Static, Cyan=Trigger)
        if (show_collider_debug) {
            for (usize i = 0; i < entities.size(); ++i) {
                const auto& e = entities[i];
                if (!e.has_collider || e.kind == EntityKind::PointLight || e.kind == EntityKind::CineCamera) continue;
                if (!e.visible && !render_controls.collide_when_hidden) continue;

                const auto* rb = (e.phys.body_id != physics::kInvalidBody) ? rigid_world_.get_body(e.phys.body_id) : nullptr;
                Vec4 ccol{0.52f, 0.72f, 0.80f, 0.48f}; // Static = Cool Grey-Teal
                if (!e.visible) {
                    ccol = {0.96f, 0.75f, 0.29f, 0.55f};
                } else if (e.phys.is_trigger) {
                    ccol = {0.18f, 0.90f, 0.96f, 0.78f}; // Trigger = Cyan
                } else if (e.phys.body_type == physics::BodyType::Kinematic) {
                    ccol = {0.96f, 0.82f, 0.24f, 0.78f}; // Kinematic = Yellow
                } else if (e.phys.body_type == physics::BodyType::Dynamic) {
                    ccol = (rb && rb->is_sleeping)
                        ? Vec4{0.26f, 0.58f, 0.98f, 0.72f}  // Sleeping = Blue
                        : Vec4{0.18f, 0.94f, 0.48f, 0.82f}; // Awake Dynamic = Bright Green
                }
                const f32 th = (static_cast<int>(i) == selected ? 2.0f : 1.25f) * sc;
                const Vec3 c = e.world_center();
                const Vec3 he{std::max(0.02f, e.half_extents.x * std::abs(e.scale.x)),
                              std::max(0.02f, e.half_extents.y * std::abs(e.scale.y)),
                              std::max(0.02f, e.half_extents.z * std::abs(e.scale.z))};

                if (e.phys.shape == physics::ShapeType::Sphere) {
                    wire_sphere(c, std::max({he.x, he.y, he.z}), ccol, th, 20);
                } else if (e.phys.shape == physics::ShapeType::Capsule) {
                    const f32 r = std::max(0.02f, (he.x + he.z) * 0.5f);
                    const f32 hh = std::max(0.0f, he.y - r);
                    const Vec3 rx = e.right_dir();
                    const Vec3 ry = e.up_dir();
                    const Vec3 rz = e.forward_dir();
                    const Vec3 top = c + ry * hh;
                    const Vec3 bot = c - ry * hh;
                    wire_circle(top, rx, rz, r, ccol, th, 18);
                    wire_circle(bot, rx, rz, r, ccol, th, 18);
                    wire_circle(top, rx, ry, r, ccol, th * 0.85f, 16);
                    wire_circle(bot, rz, ry, r, ccol, th * 0.85f, 16);
                    line_3d(bot + rx * r, top + rx * r, th, ccol);
                    line_3d(bot - rx * r, top - rx * r, th, ccol);
                    line_3d(bot + rz * r, top + rz * r, th, ccol);
                    line_3d(bot - rz * r, top - rz * r, th, ccol);
                } else if (const u8 shp = cloth_shape_of(e); shp == 1u) {
                    wire_sphere(c, (he.x + he.y + he.z) / 3.0f, ccol, th, 20);
                } else if (shp == 2u) { // cylinder along local Y (what cloth + mesh collision really use)
                    const f32 r = 0.5f * (he.x + he.z);
                    const Vec3 rx = e.right_dir(), ry = e.up_dir(), rz = e.forward_dir();
                    const Vec3 top = c + ry * he.y, bot = c - ry * he.y;
                    wire_circle(top, rx, rz, r, ccol, th, 24);
                    wire_circle(bot, rx, rz, r, ccol, th, 24);
                    for (int k = 0; k < 8; ++k) {
                        const f32 a = 6.2831853f * static_cast<f32>(k) / 8.0f;
                        const Vec3 o = rx * (std::cos(a) * r) + rz * (std::sin(a) * r);
                        line_3d(bot + o, top + o, th * 0.85f, ccol);
                    }
                } else if (uses_mesh_collision(e)) {
                    // exact triangle collision: outline the box faintly, the mesh itself is the collider
                    wire_obb(e, Vec4{ccol.x, ccol.y, ccol.z, ccol.w * 0.35f}, th * 0.8f);
                } else {
                    wire_obb(e, ccol, th);
                }

                // Draw Velocity Vector for moving dynamic bodies
                if (rb && rb->is_movable() && !rb->is_sleeping && math::length(rb->linear_velocity) > 0.15f) {
                    line_3d(c, c + rb->linear_velocity * 0.25f, 1.8f * sc, Vec4{1.0f, 0.72f, 0.16f, 0.92f});
                }
            }
            // Draw Live Contact Points & Collision Normals (Red dots + Yellow normals!)
            for (const auto& dc : rigid_world_.debug_contacts()) {
                Vec2 sp{};
                if (proj_pt(dc.point, sp)) {
                    ui.circle_filled(sp.x, sp.y, 3.2f * sc, Vec4{1.0f, 0.24f, 0.30f, 0.95f}, 10);
                }
                line_3d(dc.point, dc.point + dc.normal * 0.32f, 1.5f * sc, Vec4{1.0f, 0.88f, 0.22f, 0.90f});
            }
        }

        // ---- 3. LIGHT ATTENUATION SPHERES & SPOT CONES (MegaLights Range Audit!)
        if (show_light_debug) {
            for (usize i = 0; i < entities.size(); ++i) {
                const auto& e = entities[i];
                if (!e.visible || e.kind != EntityKind::PointLight) continue;
                const bool is_sel = (static_cast<int>(i) == selected);
                const Vec4 lcol{std::max(0.35f, e.light->color.x), std::max(0.35f, e.light->color.y),
                                std::max(0.35f, e.light->color.z), is_sel ? 0.85f : 0.42f};
                wire_sphere(e.position, std::clamp(e.light->range, 0.5f, 40.0f), lcol, (is_sel ? 1.5f : 1.0f) * sc, 24);
                wire_sphere(e.position, std::max(0.18f, e.light->radius), Vec4{1.0f, 0.92f, 0.55f, 0.90f}, 1.3f * sc, 14);
                if (e.light->type == renderer::LightType::Spot) {
                    const Vec3 dir = e.forward_dir();
                    const Vec3 rgt = e.right_dir();
                    const Vec3 upv = e.up_dir();
                    const f32 len = std::min(e.light->range, 10.0f);
                    const f32 rad = std::tan(math::radians(std::clamp(e.light->outer_deg, 5.0f, 80.0f))) * len;
                    const Vec3 base = e.position + dir * len;
                    wire_circle(base, rgt, upv, rad, lcol, 1.3f * sc, 20);
                    line_3d(e.position, base + rgt * rad, 1.2f * sc, lcol);
                    line_3d(e.position, base - rgt * rad, 1.2f * sc, lcol);
                    line_3d(e.position, base + upv * rad, 1.2f * sc, lcol);
                    line_3d(e.position, base - upv * rad, 1.2f * sc, lcol);
                }
            }
        }

        // ---- 4. 3D SPATIAL AUDIO HRTF ZONES (Water Pool & Interactive 3D Emitters!)
        if (show_audio_debug) {
            for (const auto& e : entities) {
                if (!e.visible) continue;
                f32 inner_r = 0.0f, outer_r = 0.0f;
                const char* tag = nullptr;
                if (e.kind == EntityKind::Water) { inner_r = 2.0f; outer_r = 16.0f; tag = "3D AUDIO: WATER POOL (HRTF)"; }
                else if (e.kind == EntityKind::DestructibleWall) { inner_r = 1.5f; outer_r = 18.0f; tag = "3D AUDIO: DESTRUCTION"; }
                if (outer_r > 0.0f) {
                    const Vec3 c = e.world_center();
                    wire_circle(c, {1, 0, 0}, {0, 0, 1}, inner_r, Vec4{0.20f, 0.92f, 0.78f, 0.88f}, 1.6f * sc, 24);
                    wire_sphere(c, outer_r, Vec4{0.20f, 0.78f, 0.98f, 0.34f}, 1.0f * sc, 24);
                    Vec2 sp{};
                    if (tag && proj_pt(c + Vec3{0.0f, 0.65f, 0.0f}, sp)) {
                        const f32 tw = ui.measure_text(tag, 10.5f * sc) + 12.0f * sc;
                        ui.rect_rounded(sp.x - tw * 0.5f, sp.y - 10.0f * sc, tw, 18.0f * sc, 4.0f * sc,
                                        renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.85f), Vec4{0.20f, 0.92f, 0.78f, 0.75f}, 1.0f * sc);
                        ui.text(sp.x - tw * 0.5f + 6.0f * sc, sp.y - 7.0f * sc, tag, 10.5f * sc, Vec4{0.46f, 0.98f, 0.86f, 1.0f});
                    }
                }
            }
        }

        // ---- 5. MULTI-SELECT AZURE OBB HIGHLIGHTS (Ctrl+Click Selection Group!)
        if (multi_selected_.size() > 1u && show_selection_box) {
            for (int idx : multi_selected_) {
                if (idx == selected || idx < 0 || idx >= static_cast<int>(entities.size())) continue;
                const auto& e = entities[static_cast<usize>(idx)];
                if (!e.visible) continue;
                wire_obb(e, Vec4{0.1843f, 0.4824f, 1.0000f, 0.88f}, 1.7f * sc);
            }
        }

        // ---- 6. SURFACE CONTACT LOCK VISUAL FEEDBACK (Glowing Emerald Contact Patch at 0.000m!)
        if (surface_contact_.timer > 0.0f) {
            const f32 alpha = std::clamp(surface_contact_.timer / 0.22f, 0.0f, 1.0f);
            const Vec4 c_edge{0.231f, 0.941f, 0.569f, 0.95f * alpha};
            const Vec4 c_fill{0.140f, 0.840f, 0.480f, 0.22f * alpha};
            const Vec3 c = surface_contact_.center;
            const Vec3 h = surface_contact_.half_size;
            Vec3 q[4];
            if (surface_contact_.axis == 0) {
                q[0] = {c.x, c.y - h.y, c.z - h.z};
                q[1] = {c.x, c.y + h.y, c.z - h.z};
                q[2] = {c.x, c.y + h.y, c.z + h.z};
                q[3] = {c.x, c.y - h.y, c.z + h.z};
            } else if (surface_contact_.axis == 1) {
                q[0] = {c.x - h.x, c.y, c.z - h.z};
                q[1] = {c.x + h.x, c.y, c.z - h.z};
                q[2] = {c.x + h.x, c.y, c.z + h.z};
                q[3] = {c.x - h.x, c.y, c.z + h.z};
            } else {
                q[0] = {c.x - h.x, c.y - h.y, c.z};
                q[1] = {c.x + h.x, c.y - h.y, c.z};
                q[2] = {c.x + h.x, c.y + h.y, c.z};
                q[3] = {c.x - h.x, c.y + h.y, c.z};
            }
            Vec2 qp[4]{};
            if (proj_pt(q[0], qp[0]) && proj_pt(q[1], qp[1]) && proj_pt(q[2], qp[2]) && proj_pt(q[3], qp[3])) {
                ui.triangle(qp[0].x, qp[0].y, qp[1].x, qp[1].y, qp[2].x, qp[2].y, c_fill);
                ui.triangle(qp[0].x, qp[0].y, qp[2].x, qp[2].y, qp[3].x, qp[3].y, c_fill);
            }
            for (int k = 0; k < 4; ++k) {
                line_3d(q[k], q[(k + 1) % 4], 2.2f * sc, c_edge);
            }
            Vec2 cp{};
            if (proj_pt(c, cp)) {
                const std::string lbl = surface_contact_.target_name.empty()
                    ? "SURFACE LOCK (0.00m)"
                    : std::format("SNAP: {}", surface_contact_.target_name);
                const f32 tw = ui.measure_text(lbl, 10.5f * sc) + 14.0f * sc;
                ui.rect_rounded(cp.x - tw * 0.5f, cp.y - 24.0f * sc, tw, 19.0f * sc, 5.0f * sc,
                                Vec4{0.039f, 0.095f, 0.070f, 0.88f * alpha}, c_edge, 1.1f * sc);
                ui.text(cp.x - tw * 0.5f + 7.0f * sc, cp.y - 20.5f * sc, lbl, 10.5f * sc,
                        Vec4{0.58f, 1.00f, 0.78f, alpha});
            }
        }

        draw_fracture_debug_overlay(ui, proj_pt, m_x, m_y, sc);

        ui.pop_clip();
    }

    // ============================================================ ULTRA-LIGHTWEIGHT LEVEL-DESIGN SURFACE SNAP ENGINE
    // Exact tight world AABB:
    //  1) Editable PolyMesh: transforms actual mesh vertices for 0.000m exact contact (even on rotated cylinders/bevels!).
    //  2) Flat Plane / GridFloor: uses true visual plane Y=0 (NEVER the fake +5..8cm physics box thickness that caused floating!).
    //  3) Standard Meshes / OBBs: exact rotated/scaled OBB tight world AABB.
    static void compute_world_aabb(const CraftEntity& e, Vec3& out_center, Vec3& out_he) noexcept {
        if (e.poly_mesh.has_value() && !e.poly_mesh->vertices.empty()) {
            const Mat4 M = e.model_matrix();
            Vec3 mn{ 1e30f,  1e30f,  1e30f};
            Vec3 mx{-1e30f, -1e30f, -1e30f};
            for (const Vec3& lv : e.poly_mesh->vertices) {
                const Vec3 wv = math::transform_point(M, lv);
                mn.x = std::min(mn.x, wv.x); mn.y = std::min(mn.y, wv.y); mn.z = std::min(mn.z, wv.z);
                mx.x = std::max(mx.x, wv.x); mx.y = std::max(mx.y, wv.y); mx.z = std::max(mx.z, wv.z);
            }
            out_center = (mn + mx) * 0.5f;
            out_he = (mx - mn) * 0.5f;
            return;
        }
        const Mat4 R = e.rotation_matrix();
        if (e.kind == EntityKind::Plane) {
            // Flat visual plane lies at local y = 0 (ignore fake 5-8 cm picker/collider half_extents.y!).
            const Vec3 he_s{
                std::abs(e.half_extents.x * e.scale.x),
                0.0f,
                std::abs(e.half_extents.z * e.scale.z),
            };
            out_center = math::transform_point(e.model_matrix(), {e.local_center.x, 0.0f, e.local_center.z});
            out_he = {
                std::abs(R.m[0][0]) * he_s.x + std::abs(R.m[2][0]) * he_s.z,
                std::abs(R.m[0][1]) * he_s.x + std::abs(R.m[2][1]) * he_s.z,
                std::abs(R.m[0][2]) * he_s.x + std::abs(R.m[2][2]) * he_s.z,
            };
            return;
        }
        const Vec3 he_s{
            std::abs(e.half_extents.x * e.scale.x),
            std::abs(e.half_extents.y * e.scale.y),
            std::abs(e.half_extents.z * e.scale.z),
        };
        out_center = e.world_center();
        out_he = {
            std::abs(R.m[0][0]) * he_s.x + std::abs(R.m[1][0]) * he_s.y + std::abs(R.m[2][0]) * he_s.z,
            std::abs(R.m[0][1]) * he_s.x + std::abs(R.m[1][1]) * he_s.y + std::abs(R.m[2][1]) * he_s.z,
            std::abs(R.m[0][2]) * he_s.x + std::abs(R.m[1][2]) * he_s.y + std::abs(R.m[2][2]) * he_s.z,
        };
    }

    static f32 vec3_comp(const Vec3& v, int ax) noexcept {
        return ax == 0 ? v.x : (ax == 1 ? v.y : v.z);
    }

    static void vec3_set_comp(Vec3& v, int ax, f32 val) noexcept {
        if (ax == 0) v.x = val;
        else if (ax == 1) v.y = val;
        else v.z = val;
    }

    // Non-Penetrating Surface Contact Lock & Magnetic Flush Snap along one world axis!
    // Guarantees: when dragging a surface against any other solid surface, it snaps flush at 0.000m and NEVER penetrates!
    // Hold [Alt] while dragging to temporarily bypass surface snap when intentional overlap is desired.
    [[nodiscard]] f32 resolve_surface_snap_axis(int ent_idx, int axis, const Vec3& start_pos,
                                                f32 desired_delta, bool bypass_alt) noexcept {
        if (!surface_snap_enabled || bypass_alt || std::abs(desired_delta) < 1e-6f) return desired_delta;
        if (ent_idx < 0 || ent_idx >= static_cast<int>(entities.size())) return desired_delta;
        const auto& mv = entities[static_cast<usize>(ent_idx)];
        if (mv.kind == EntityKind::PointLight || mv.kind == EntityKind::CineCamera ||
            mv.kind == EntityKind::PlayerPawn || mv.kind == EntityKind::Water || mv.kind == EntityKind::Terrain) {
            return desired_delta;
        }

        // Compute moving entity world AABB at start_pos (translation preserves rotation/scale extents!)
        Vec3 cur_c{}, mv_he{};
        compute_world_aabb(mv, cur_c, mv_he);
        const Vec3 center_offset = cur_c - mv.position;
        const Vec3 start_c = start_pos + center_offset;

        const int a1 = (axis + 1) % 3;
        const int a2 = (axis + 2) % 3;
        const f32 sc0 = vec3_comp(start_c, axis);
        const f32 mh  = vec3_comp(mv_he, axis);
        const f32 sc1 = vec3_comp(start_c, a1), mh1 = vec3_comp(mv_he, a1);
        const f32 sc2 = vec3_comp(start_c, a2), mh2 = vec3_comp(mv_he, a2);
        const f32 magnet = std::clamp(surface_snap_magnet, 0.02f, 0.35f);
        constexpr f32 kSlideEps = 0.005f;   // Allows flush side-by-side walls to slide parallel without false locking!
        constexpr f32 kStartTol = 0.030f;   // Tolerance if already resting flush at drag start

        bool has_hard_stop = false;
        f32 best_delta = desired_delta;
        Vec3 best_patch_c = start_c;
        Vec3 best_patch_h = mv_he;
        std::string best_target;

        // Soft adjacent edge-alignment snap (lower priority than hard surface collision!)
        bool has_edge_align = false;
        f32 edge_align_delta = desired_delta;
        f32 edge_align_err = 0.065f;

        for (usize oi = 0; oi < entities.size(); ++oi) {
            if (static_cast<int>(oi) == ent_idx) continue;
            if (is_entity_selected(static_cast<int>(oi))) continue;
            const auto& other = entities[oi];
            if (!other.visible) continue;
            if (mv.group_id != 0u && other.group_id == mv.group_id) continue;
            if (other.kind == EntityKind::PointLight || other.kind == EntityKind::CineCamera ||
                other.kind == EntityKind::PlayerPawn || other.kind == EntityKind::Water ||
                other.kind == EntityKind::Terrain) {
                continue;
            }
            const bool solid_snap_target = other.has_collider || other.kind == EntityKind::Plane ||
                                           other.kind == EntityKind::Mesh || other.kind == EntityKind::GridBox ||
                                           other.kind == EntityKind::DestructibleWall;
            if (!solid_snap_target) continue;

            Vec3 oc{}, ohe{};
            compute_world_aabb(other, oc, ohe);
            const f32 oc1 = vec3_comp(oc, a1), oh1 = vec3_comp(ohe, a1);
            const f32 oc2 = vec3_comp(oc, a2), oh2 = vec3_comp(ohe, a2);

            const f32 ov1_min = std::max(sc1 - mh1, oc1 - oh1);
            const f32 ov1_max = std::min(sc1 + mh1, oc1 + oh1);
            const f32 ov2_min = std::max(sc2 - mh2, oc2 - oh2);
            const f32 ov2_max = std::min(sc2 + mh2, oc2 + oh2);
            const bool overlaps_perp = (ov1_max - ov1_min > kSlideEps) && (ov2_max - ov2_min > kSlideEps);

            const f32 oc0 = vec3_comp(oc, axis);
            const f32 oh0 = vec3_comp(ohe, axis);
            const f32 o_min = oc0 - oh0;
            const f32 o_max = oc0 + oh0;

            if (!overlaps_perp) {
                // Adjacent neighbor check for subtle flush edge alignment (e.g. aligning two modular wall pieces!)
                const f32 gap1 = std::max(0.0f, std::max((oc1 - oh1) - (sc1 + mh1), (sc1 - mh1) - (oc1 + oh1)));
                const f32 gap2 = std::max(0.0f, std::max((oc2 - oh2) - (sc2 + mh2), (sc2 - mh2) - (oc2 + oh2)));
                if (gap1 <= 0.35f && gap2 <= 0.35f) {
                    const f32 tc0 = sc0 + desired_delta;
                    const f32 d_min_align = (o_min + mh) - sc0; // align min faces
                    const f32 d_max_align = (o_max - mh) - sc0; // align max faces
                    if (std::abs((tc0 - mh) - o_min) < edge_align_err) {
                        edge_align_err = std::abs((tc0 - mh) - o_min);
                        edge_align_delta = d_min_align;
                        has_edge_align = true;
                    }
                    if (std::abs((tc0 + mh) - o_max) < edge_align_err) {
                        edge_align_err = std::abs((tc0 + mh) - o_max);
                        edge_align_delta = d_max_align;
                        has_edge_align = true;
                    }
                }
                continue;
            }

            // HARD NON-PENETRATION STOP + EXACT 0.000m MAGNETIC FLUSH CONTACT!
            if (desired_delta > 0.0f) {
                if (sc0 + mh <= o_min + kStartTol) {
                    const f32 stop_d = (o_min - mh) - sc0;
                    if (desired_delta >= stop_d - magnet) {
                        if (!has_hard_stop || stop_d < best_delta) {
                            has_hard_stop = true;
                            best_delta = stop_d;
                            best_patch_c = start_c;
                            vec3_set_comp(best_patch_c, axis, o_min);
                            vec3_set_comp(best_patch_c, a1, (ov1_min + ov1_max) * 0.5f);
                            vec3_set_comp(best_patch_c, a2, (ov2_min + ov2_max) * 0.5f);
                            best_patch_h = {0.0f, 0.0f, 0.0f};
                            vec3_set_comp(best_patch_h, a1, std::max(0.08f, (ov1_max - ov1_min) * 0.5f));
                            vec3_set_comp(best_patch_h, a2, std::max(0.08f, (ov2_max - ov2_min) * 0.5f));
                            best_target = other.name;
                        }
                    }
                }
            } else {
                if (sc0 - mh >= o_max - kStartTol) {
                    const f32 stop_d = (o_max + mh) - sc0;
                    if (desired_delta <= stop_d + magnet) {
                        if (!has_hard_stop || stop_d > best_delta) {
                            has_hard_stop = true;
                            best_delta = stop_d;
                            best_patch_c = start_c;
                            vec3_set_comp(best_patch_c, axis, o_max);
                            vec3_set_comp(best_patch_c, a1, (ov1_min + ov1_max) * 0.5f);
                            vec3_set_comp(best_patch_c, a2, (ov2_min + ov2_max) * 0.5f);
                            best_patch_h = {0.0f, 0.0f, 0.0f};
                            vec3_set_comp(best_patch_h, a1, std::max(0.08f, (ov1_max - ov1_min) * 0.5f));
                            vec3_set_comp(best_patch_h, a2, std::max(0.08f, (ov2_max - ov2_min) * 0.5f));
                            best_target = other.name;
                        }
                    }
                }
            }
        }

        // Also clamp downward Y movement against the world ground plane so props sit 0.000m flush & never sink!
        if (axis == 1 && desired_delta < 0.0f) {
            const f32 gh = ground_height_at(start_c.x, start_c.z);
            if (sc0 - mh >= gh - kStartTol) {
                const f32 g_stop = (gh + mh) - sc0;
                if (desired_delta <= g_stop + magnet && (!has_hard_stop || g_stop > best_delta)) {
                    has_hard_stop = true;
                    best_delta = g_stop;
                    best_patch_c = {start_c.x, gh, start_c.z};
                    best_patch_h = {std::max(0.15f, mv_he.x), 0.0f, std::max(0.15f, mv_he.z)};
                    best_target = "Ground Floor";
                }
            }
        }

        if (has_hard_stop) {
            surface_contact_.active = true;
            surface_contact_.axis = axis;
            surface_contact_.center = best_patch_c;
            surface_contact_.half_size = best_patch_h;
            surface_contact_.timer = 0.22f;
            surface_contact_.target_name = best_target;
            return best_delta;
        }
        if (has_edge_align) {
            return edge_align_delta;
        }
        return desired_delta;
    }

    // Unreal-style [End] Key: Drop selected object(s) straight down flush onto the surface below (pedestal/table/floor)!
    void snap_selected_to_surface_below(renderer::WorldRenderer& world) {
        std::vector<int> targets;
        if (multi_selected_.size() > 1u) {
            targets.assign(multi_selected_.begin(), multi_selected_.end());
        } else if (selected >= 0 && selected < static_cast<int>(entities.size())) {
            targets.push_back(selected);
        }
        if (targets.empty()) return;

        push_undo();
        int snapped_count = 0;
        for (int idx : targets) {
            if (idx < 0 || idx >= static_cast<int>(entities.size())) continue;
            auto& e = entities[static_cast<usize>(idx)];
            if (e.locked || e.is_static_village || e.kind == EntityKind::Terrain) continue;

            Vec3 ec{}, ehe{};
            compute_world_aabb(e, ec, ehe);
            const f32 cur_bottom = ec.y - ehe.y;
            f32 best_y = ground_height_at(ec.x, ec.z);
            std::string hit_name = "Ground Floor";

            for (usize oi = 0; oi < entities.size(); ++oi) {
                if (static_cast<int>(oi) == idx || is_entity_selected(static_cast<int>(oi))) continue;
                const auto& o = entities[oi];
                if (!o.visible) continue;
                if (e.group_id != 0u && o.group_id == e.group_id) continue;
                if (o.kind == EntityKind::PointLight || o.kind == EntityKind::CineCamera ||
                    o.kind == EntityKind::PlayerPawn || o.kind == EntityKind::Water ||
                    o.kind == EntityKind::Terrain) {
                    continue;
                }
                const bool solid_snap_target = o.has_collider || o.kind == EntityKind::Plane ||
                                               o.kind == EntityKind::Mesh || o.kind == EntityKind::GridBox ||
                                               o.kind == EntityKind::DestructibleWall;
                if (!solid_snap_target) continue;
                Vec3 oc{}, ohe{};
                compute_world_aabb(o, oc, ohe);
                const bool ov_x = (ec.x + ehe.x > oc.x - ohe.x + 0.005f) && (ec.x - ehe.x < oc.x + ohe.x - 0.005f);
                const bool ov_z = (ec.z + ehe.z > oc.z - ohe.z + 0.005f) && (ec.z - ehe.z < oc.z + ohe.z - 0.005f);
                if (!ov_x || !ov_z) continue;
                const f32 o_top = oc.y + ohe.y;
                if (o_top <= cur_bottom + 0.15f && o_top > best_y) {
                    best_y = o_top;
                    hit_name = o.name;
                }
            }
            e.position.y += (best_y - cur_bottom);
            sync_group_transform(e);
            surface_contact_.active = true;
            surface_contact_.axis = 1;
            surface_contact_.center = {ec.x, best_y, ec.z};
            surface_contact_.half_size = {std::max(0.15f, ehe.x), 0.0f, std::max(0.15f, ehe.z)};
            surface_contact_.timer = 0.45f;
            surface_contact_.target_name = hit_name;
            ++snapped_count;
        }
        if (snapped_count > 0) {
            world.invalidate_contact_ao();
            world.invalidate_shadows();
            toast(std::format("Snapped {} object(s) flush to {}", snapped_count, surface_contact_.target_name));
        }
    }

    // Align multi-selected objects cleanly along X, Y (base flush!), or Z to the primary selected object
    void align_multi_selected(int axis, renderer::WorldRenderer& world) {
        if (selected < 0 || selected >= static_cast<int>(entities.size()) || multi_selected_.size() < 2u) return;
        push_undo();
        Vec3 ref_c{}, ref_he{};
        compute_world_aabb(entities[static_cast<usize>(selected)], ref_c, ref_he);
        for (int idx : multi_selected_) {
            if (idx == selected || idx < 0 || idx >= static_cast<int>(entities.size())) continue;
            auto& e = entities[static_cast<usize>(idx)];
            if (e.locked) continue;
            Vec3 c{}, he{};
            compute_world_aabb(e, c, he);
            if (axis == 1) {
                // Align bases flush on Y!
                e.position.y += (ref_c.y - ref_he.y) - (c.y - he.y);
            } else {
                const f32 diff = vec3_comp(ref_c, axis) - vec3_comp(c, axis);
                vec3_set_comp(e.position, axis, vec3_comp(e.position, axis) + diff);
            }
            sync_group_transform(e);
        }
        world.invalidate_contact_ao();
        toast(axis == 0 ? "Aligned selection on X" : (axis == 1 ? "Aligned bases on Y" : "Aligned selection on Z"));
    }
