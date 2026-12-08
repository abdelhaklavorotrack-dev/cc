        // ---- 0.4. FROSTED 3D VISUAL DEBUG OVERLAYS (Grid, Colliders, Light Ranges, 3D Audio HRTF Zones, Wind Vectors, Multi-Select OBBs!)
        if (editor_mode) {
            draw_3d_debug_overlays(ui, cam, vp, m_x, m_y, m_w, m_h, sc);
            draw_3d_wind_overlays(ui, cam, vp, m_x, m_y, m_w, m_h, sc);
            if (sgb_active_) {
                Vec3 sgb_ro{}, sgb_rd{};
                screen_ray(mx, my, sgb_ro, sgb_rd);
                if (draw_sgb_viewport_and_palette(ui, world, cam, vp, input, sgb_ro, sgb_rd,
                                                  m_x, m_y, m_w, m_h, mx, my, lmb_press, sc)) {
                    pointer_over_ui_ = true; // isolate SGB clicks from regular entity picking!
                }
            }
            // Phase G: Enemy Guard patrol path (preview for the selected guard, click-to-add while drawing)
            if (draw_guard_patrol_viewport(ui, input, m_x, m_y, m_w, m_h, mx, my, lmb_press, sc, project_3d, screen_ray)) {
                pointer_over_ui_ = true;
            }
            // [Alt+S] Quick-toggle Unreal-style Simulate in Editor!
            const bool alt_dn = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);
            if (alt_dn && focused_text_id == 0 && input.was_pressed(platform::Key::S)) {
                if (is_editor_simulate_active()) stop_editor_simulate(world);
                else start_editor_simulate(world);
            }
            // Live Simulate Mode: Interactive 3D Joint Handles + Actor-Like Mouse Spring Grabbing!
            if (is_pawn_ragdoll_active()) {
                if (focused_text_id == 0 && input.was_pressed(platform::Key::J)) {
                    pawn_ragdoll_muscle_ = (pawn_ragdoll_muscle_ < 0.2f) ? 0.45f : 0.0f;
                    pawn_ragdoll_->set_muscle_strength(pawn_ragdoll_muscle_);
                    toast(pawn_ragdoll_muscle_ > 0.2f ? "SIMULATE: Active Euphoria Balance (45%)" : "SIMULATE: Limp Ragdoll");
                }
                if (focused_text_id == 0 && input.was_pressed(platform::Key::H)) {
                    // Test directional Euphoria hit reaction along camera forward!
                    const Vec3 cam_f = math::normalize(cam.target - cam.position);
                    const Vec3 imp{cam_f.x * 48.0f, 6.0f, cam_f.z * 48.0f};
                    trigger_pawn_hit_reaction(world, pawn_ragdoll_feet_, pawn_ragdoll_yaw_, {0.0f, 0.0f, 0.0f},
                                              physics::RagdollPart::Chest, imp);
                }
                const bool in_vp_sim = (mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h) &&
                                       !pointer_over_ui_ && !rmb;
                // Draw subtle interactive joint pick dots on all 16 ragdoll parts
                std::array<physics::RagdollPartPose, physics::kRagdollPartCount> jposes{};
                pawn_ragdoll_->get_pose(jposes);
                int hovered_joint = -1;
                f32 best_j_px = 24.0f * sc;
                for (usize ji = 0; ji < physics::kRagdollPartCount; ++ji) {
                    Vec2 jpx{};
                    if (!project_3d(jposes[ji].position, jpx)) continue;
                    if (jpx.x < m_x || jpx.x > m_x + m_w || jpx.y < m_y || jpx.y > m_y + m_h) continue;
                    const f32 dpx = std::hypot(mx - jpx.x, my - jpx.y);
                    if (in_vp_sim && dpx < best_j_px) {
                        best_j_px = dpx;
                        hovered_joint = static_cast<int>(ji);
                    }
                    const bool is_cur = pawn_ragdoll_->is_grabbed() &&
                                        static_cast<int>(ji) == static_cast<int>(pawn_ragdoll_->grabbed_part());
                    const f32 r = (is_cur ? 6.0f : 3.8f) * sc;
                    const Vec4 jc = is_cur ? Vec4{0.20f, 0.95f, 1.0f, 0.95f} : Vec4{0.20f, 0.82f, 0.96f, 0.55f};
                    ui.rect_rounded(jpx.x - r, jpx.y - r, r * 2.0f, r * 2.0f, r, jc, renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.85f), 1.0f * sc);
                }
                if (hovered_joint >= 0 && !pawn_ragdoll_->is_grabbed()) {
                    Vec2 hpx{};
                    if (project_3d(jposes[static_cast<usize>(hovered_joint)].position, hpx)) {
                        const char* lbl = ragdoll_part_label(static_cast<physics::RagdollPart>(hovered_joint));
                        const f32 tw = ui.measure_text(lbl, 11.0f * sc) + 12.0f * sc;
                        ui.rect_rounded(hpx.x + 10.0f * sc, hpx.y - 11.0f * sc, tw, 20.0f * sc, 5.0f * sc,
                                        renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.88f), Vec4{0.20f, 0.88f, 1.0f, 0.85f}, 1.0f * sc);
                        ui.text(hpx.x + 16.0f * sc, hpx.y - 6.0f * sc, lbl, 11.0f * sc, renderer::kNovaStudioTheme.text);
                    }
                }
                if (in_vp_sim && lmb_press) {
                    Vec3 ro{}, rd{};
                    screen_ray(mx, my, ro, rd);
                    const auto hit = pawn_ragdoll_->grab_ray(ro, rd, 40.0f);
                    if (hit.hit) {
                        pawn_ragdoll_grab_dist_ = std::clamp(hit.distance, 0.8f, 30.0f);
                        pointer_over_ui_ = true;
                        toast(std::string("SIMULATE Grab: ") + ragdoll_part_label(hit.part));
                    }
                }
                if (lmb_down && pawn_ragdoll_->is_grabbed()) {
                    pawn_ragdoll_grab_dist_ = std::clamp(pawn_ragdoll_grab_dist_ + input.wheel_delta() * 0.65f, 0.8f, 30.0f);
                    Vec3 ro{}, rd{};
                    screen_ray(mx, my, ro, rd);
                    const Vec3 target = ro + rd * pawn_ragdoll_grab_dist_;
                    pawn_ragdoll_->update_grab(target, 1400.0f, 110.0f, 3200.0f);
                    pointer_over_ui_ = true; // isolate drag from gizmos & box selection!
                    // Draw tactile cyan spring tether from grabbed joint to cursor
                    Vec2 gp{};
                    if (project_3d(pawn_ragdoll_->grabbed_world_point(), gp)) {
                        ui.line(gp.x, gp.y, mx, my, 2.0f * sc, Vec4{0.20f, 0.94f, 1.0f, 0.90f});
                        const char* lbl = ragdoll_part_label(pawn_ragdoll_->grabbed_part());
                        const f32 tw = ui.measure_text(lbl, 11.0f * sc) + 12.0f * sc;
                        ui.rect_rounded(mx + 12.0f * sc, my - 10.0f * sc, tw, 20.0f * sc, 5.0f * sc,
                                        renderer::ui_alpha(renderer::kNovaStudioTheme.panel_header, 0.92f), Vec4{0.25f, 0.94f, 1.0f, 0.95f}, 1.0f * sc);
                        ui.text(mx + 18.0f * sc, my - 5.0f * sc, lbl, 11.0f * sc, renderer::kNovaStudioTheme.text);
                    }
                } else if (!lmb_down && pawn_ragdoll_->is_grabbed()) {
                    pawn_ragdoll_->release_grab();
                }
            }
            // NOVA Pose Editor: joint handles, FK / IK drags and its panel (24_pose_editor.inl)
            dynamic_orbit_vp_x = m_x; dynamic_orbit_vp_y = m_y; dynamic_orbit_vp_w = m_w; dynamic_orbit_vp_h = m_h;
            if (editor_mode && pose_ui_.active && !is_pawn_ragdoll_active()) {
                draw_pose_editor_viewport(ui, input, cam, m_x, m_y, m_w, m_h, mx, my, lmb_press, lmb_down, rmb, sc,
                                          project_3d, screen_ray);
            }
            // Dynamic Alt+RMB Focus Orbit pivot indicator (sleek glowing 3D crosshair at exact pivot point!)
            if (editor_mode && dynamic_orbit_active) {
                Vec2 ps{};
                if (project_3d(dynamic_orbit_pivot, ps) && ps.x >= m_x && ps.x <= m_x + m_w && ps.y >= m_y && ps.y <= m_y + m_h) {
                    const f32 r = 9.0f * sc;
                    const Vec4 col{0.24f, 0.90f, 1.0f, 0.92f};
                    ui.circle_filled(ps.x, ps.y, r * 1.4f, Vec4{0.20f, 0.85f, 1.0f, 0.16f}, 20);
                    ui.circle_outline(ps.x, ps.y, r, 2.2f * sc, renderer::ui_alpha(renderer::kNovaStudioTheme.chrome, 0.55f), 24);
                    ui.circle_outline(ps.x, ps.y, r, 1.6f * sc, col, 24);
                    ui.circle_filled(ps.x, ps.y, 2.8f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.96f}, 12);
                    const f32 tk = r + 5.0f * sc;
                    ui.line(ps.x - tk, ps.y, ps.x - r * 0.55f, ps.y, 1.5f * sc, col);
                    ui.line(ps.x + r * 0.55f, ps.y, ps.x + tk, ps.y, 1.5f * sc, col);
                    ui.line(ps.x, ps.y - tk, ps.x, ps.y - r * 0.55f, 1.5f * sc, col);
                    ui.line(ps.x, ps.y + r * 0.55f, ps.x, ps.y + tk, 1.5f * sc, col);
                }
            }
            // NOVA Smart Actor 3D Drag-Drop Ghost Preview, Tactical Editor Markup, and Play Mode [E] HUD!
            if (smart_link_picking_active_ && input.was_pressed(platform::Key::Escape)) {
                smart_link_picking_active_ = false;
                toast("Cancelled Event Wiring target pick");
            }
            draw_smart_actor_viewport_overlays(ui, input, m_x, m_y, m_w, m_h, mx, my, sc, project_3d, raycast_ground);
            if (show_navmesh_overlay_ && navmesh_.valid()) {
                if (viewport_layout != ViewportLayout::Single) ui.push_clip(m_x, m_y, m_w, m_h);
                const auto edges = navmesh_.debug_edges(cam.position, 42.0f, 3200u);
                for (const auto& ed : edges) {
                    Vec2 sa{}, sb{};
                    if (project_3d(ed.a, sa) && project_3d(ed.b, sb)) {
                        const Vec4 ec = ed.is_climb ? Vec4{1.00f, 0.72f, 0.20f, 0.85f}
                                                    : Vec4{0.12f, 0.86f, 0.96f, 0.42f};
                        ui.line(sa.x, sa.y, sb.x, sb.y, (ed.is_climb ? 1.8f : 1.1f) * sc, ec);
                    }
                }
                for (const auto& np : ai_npcs_) {
                    const auto& path = np->brain.current_path();
                    for (usize pi = 0; pi + 1u < path.size(); ++pi) {
                        Vec2 sa{}, sb{};
                        if (project_3d(path[pi] + Vec3{0.0f, 0.22f, 0.0f}, sa) &&
                            project_3d(path[pi + 1u] + Vec3{0.0f, 0.22f, 0.0f}, sb)) {
                            ui.line(sa.x, sa.y, sb.x, sb.y, 2.6f * sc, Vec4{0.18f, 1.00f, 0.55f, 0.95f});
                        }
                    }
                }
                if (viewport_layout != ViewportLayout::Single) ui.pop_clip();
            }
        }

        // ---- 0.5. UNREAL-STYLE 3D CINE CAMERA FRUSTUMS & PLAYER PAWN DIRECTION ARROWS ----
        if (editor_mode && !mesh_edit.active && show_camera_debug) {
            if (viewport_layout != ViewportLayout::Single) {
                ui.push_clip(m_x, m_y, m_w, m_h);
            }
            for (usize ei = 0; ei < entities.size(); ++ei) {
                const CraftEntity& e = entities[ei];
                if (!e.visible) continue;
                const bool is_sel = (static_cast<int>(ei) == selected);
                if (e.kind == EntityKind::CineCamera && static_cast<int>(ei) != piloted_camera_entity) {
                    const Vec3 p0 = e.position;
                    const Vec3 fwd = e.forward_dir();
                    const Vec3 rgt = e.right_dir();
                    const Vec3 upv = e.up_dir();
                    const f32 vfov = renderer::vertical_fov_from_focal(e.camera->focal_mm, e.camera->sensor);
                    const f32 dist = 1.65f;
                    const f32 hh = std::tan(vfov * 0.5f) * dist;
                    const f32 hw = hh * 1.7778f;
                    const Vec3 fc = p0 + fwd * dist;
                    const Vec3 c[4] = {
                        fc - rgt * hw + upv * hh,
                        fc + rgt * hw + upv * hh,
                        fc + rgt * hw - upv * hh,
                        fc - rgt * hw - upv * hh,
                    };
                    const Vec4 fcol = is_sel ? Vec4{0.82f, 0.52f, 1.00f, 0.96f} : Vec4{0.58f, 0.36f, 0.92f, 0.55f};
                    Vec2 sp0{}, sc2[4]{};
                    bool v0 = project_3d(p0, sp0);
                    bool vc[4]{};
                    for (int k = 0; k < 4; ++k) vc[k] = project_3d(c[k], sc2[k]);
                    for (int k = 0; k < 4; ++k) {
                        if (v0 && vc[k]) ui.line(sp0.x, sp0.y, sc2[k].x, sc2[k].y, (is_sel ? 2.0f : 1.3f) * sc, fcol);
                        if (vc[k] && vc[(k + 1) % 4]) ui.line(sc2[k].x, sc2[k].y, sc2[(k + 1) % 4].x, sc2[(k + 1) % 4].y, (is_sel ? 2.0f : 1.3f) * sc, fcol);
                    }
                    // Top "UP" indicator triangle (Unreal CineCamera hallmark!)
                    Vec2 u_l{}, u_r{}, u_t{};
                    if (project_3d(fc - rgt * (hw * 0.32f) + upv * (hh * 1.04f), u_l) &&
                        project_3d(fc + rgt * (hw * 0.32f) + upv * (hh * 1.04f), u_r) &&
                        project_3d(fc + upv * (hh * 1.38f), u_t)) {
                        ui.triangle(u_l.x, u_l.y, u_r.x, u_r.y, u_t.x, u_t.y, fcol);
                    }
                } else if (e.kind == EntityKind::PlayerPawn) {
                    const Vec3 p0 = e.position + Vec3{0.0f, 0.08f, 0.0f};
                    const Vec3 fwd = e.forward_dir();
                    const Vec3 rgt = e.right_dir();
                    const Vec4 pcol = e.pawn->active_spawn
                                          ? (is_sel ? Vec4{0.24f, 1.00f, 0.68f, 0.98f} : Vec4{0.16f, 0.88f, 0.56f, 0.78f})
                                          : Vec4{0.52f, 0.62f, 0.68f, 0.55f};
                    // Ground PlayerStart ring
                    constexpr int kSegs = 24;
                    Vec2 prev{};
                    bool prev_ok = false;
                    for (int s = 0; s <= kSegs; ++s) {
                        const f32 ang = (static_cast<f32>(s) / kSegs) * 2.0f * math::kPi;
                        const Vec3 wp = p0 + (rgt * std::cos(ang) + fwd * std::sin(ang)) * 0.62f;
                        Vec2 pt{};
                        const bool ok = project_3d(wp, pt);
                        if (ok && prev_ok) ui.line(prev.x, prev.y, pt.x, pt.y, (is_sel ? 2.4f : 1.6f) * sc, pcol);
                        prev = pt;
                        prev_ok = ok;
                    }
                    // Bold forward facing arrow showing exact Play spawn direction!
                    const Vec3 a0 = e.position + Vec3{0.0f, 0.95f, 0.0f};
                    const Vec3 a1 = a0 + fwd * 1.35f;
                    const Vec3 al = a1 - fwd * 0.30f - rgt * 0.22f;
                    const Vec3 ar = a1 - fwd * 0.30f + rgt * 0.22f;
                    Vec2 s0{}, s1{}, sl{}, sr{};
                    if (project_3d(a0, s0) && project_3d(a1, s1)) {
                        ui.line(s0.x, s0.y, s1.x, s1.y, 2.8f * sc, pcol);
                        if (project_3d(al, sl) && project_3d(ar, sr)) {
                            ui.triangle(s1.x, s1.y, sl.x, sl.y, sr.x, sr.y, pcol);
                        }
                    }
                } else if (e.kind == EntityKind::RigidEmitter) {
                    const Vec3 p0 = e.position;
                    const Vec3 rgt = e.right_dir();
                    const Vec3 upv = e.up_dir();
                    const Vec3 fwd = e.forward_dir();
                    const Vec3 ext{
                        std::max(0.08f, std::abs(e.emitter->cfg.shape_extents.x * e.scale.x)),
                        std::max(0.06f, std::abs(e.emitter->cfg.shape_extents.y * e.scale.y)),
                        std::max(0.08f, std::abs(e.emitter->cfg.shape_extents.z * e.scale.z)),
                    };
                    const Vec4 ecol = e.emitter->cfg.active
                                          ? (is_sel ? Vec4{0.18f, 0.96f, 1.00f, 0.98f} : Vec4{0.16f, 0.78f, 0.96f, 0.72f})
                                          : (is_sel ? Vec4{0.96f, 0.68f, 0.24f, 0.95f} : Vec4{0.72f, 0.56f, 0.30f, 0.58f});
                    const f32 lw = (is_sel ? 2.2f : 1.4f) * sc;
                    if (e.emitter->cfg.shape == physics::EmitterShape::Pyramid) {
                        // Crisp 3D Pyramid Emitter wireframe: X-Size x Y-Size emission plane + spread frustum!
                        const f32 hx = std::max(0.04f, std::abs(e.emitter->cfg.shape_extents.x * e.scale.x));
                        const f32 hz = std::max(0.04f, std::abs(e.emitter->cfg.shape_extents.z * e.scale.z));
                        const f32 depth = std::clamp(0.75f + e.emitter->cfg.initial_speed * 0.14f, 0.70f, 1.85f);
                        const f32 fx = hx + depth * std::tan(math::radians(std::clamp(e.emitter->cfg.angle_horizontal_deg, 0.0f, 150.0f) * 0.5f));
                        const f32 fz = hz + depth * std::tan(math::radians(std::clamp(e.emitter->cfg.angle_vertical_deg, 0.0f, 150.0f) * 0.5f));
                        Vec3 pc[8]{
                            p0 - rgt * hx - fwd * hz, p0 + rgt * hx - fwd * hz,
                            p0 + rgt * hx + fwd * hz, p0 - rgt * hx + fwd * hz,
                            p0 - upv * depth - rgt * fx - fwd * fz, p0 - upv * depth + rgt * fx - fwd * fz,
                            p0 - upv * depth + rgt * fx + fwd * fz, p0 - upv * depth - rgt * fx + fwd * fz,
                        };
                        Vec2 ps[8]{}; bool pok[8]{};
                        for (int ci = 0; ci < 8; ++ci) pok[ci] = project_3d(pc[ci], ps[ci]);
                        const Vec4 fcol{ecol.x, ecol.y, ecol.z, ecol.w * 0.52f};
                        for (int ci = 0; ci < 4; ++ci) {
                            const int nxt = (ci + 1) & 3;
                            if (pok[ci] && pok[nxt]) ui.line(ps[ci].x, ps[ci].y, ps[nxt].x, ps[nxt].y, lw, ecol);
                            if (pok[ci + 4] && pok[nxt + 4]) ui.line(ps[ci + 4].x, ps[ci + 4].y, ps[nxt + 4].x, ps[nxt + 4].y, lw * 0.72f, fcol);
                            if (pok[ci] && pok[ci + 4]) ui.line(ps[ci].x, ps[ci].y, ps[ci + 4].x, ps[ci + 4].y, lw * 0.72f, fcol);
                        }
                        // Inner emitter plane crosshair
                        if (pok[0] && pok[2]) ui.line(ps[0].x, ps[0].y, ps[2].x, ps[2].y, lw * 0.55f, fcol);
                        if (pok[1] && pok[3]) ui.line(ps[1].x, ps[1].y, ps[3].x, ps[3].y, lw * 0.55f, fcol);
                    } else if (e.emitter->cfg.shape == physics::EmitterShape::Cone) {
                        // 3D Cone Emitter wireframe: base disk + flared spread ring + 4 generator ribs!
                        const f32 rad0 = std::max(0.05f, ext.x);
                        const f32 depth = std::clamp(0.75f + e.emitter->cfg.initial_speed * 0.14f, 0.70f, 1.85f);
                        const f32 cone_deg = (e.emitter->cfg.angle_horizontal_deg > 0.01f || e.emitter->cfg.angle_vertical_deg > 0.01f)
                            ? 0.5f * std::max(e.emitter->cfg.angle_horizontal_deg, e.emitter->cfg.angle_vertical_deg)
                            : e.emitter->cfg.spread_deg;
                        const f32 rad1 = rad0 + depth * std::tan(math::radians(std::clamp(cone_deg, 0.0f, 75.0f)));
                        const Vec3 p1 = p0 - upv * depth;
                        const Vec4 fcol{ecol.x, ecol.y, ecol.z, ecol.w * 0.52f};
                        constexpr int kSegs = 24;
                        Vec2 prev0{}, prev1{}; bool okp0 = false, okp1 = false;
                        for (int s = 0; s <= kSegs; ++s) {
                            const f32 ang = (static_cast<f32>(s) / kSegs) * 2.0f * math::kPi;
                            const Vec3 dir_r = rgt * std::cos(ang) + fwd * std::sin(ang);
                            Vec2 pt0{}, pt1{};
                            const bool ok0 = project_3d(p0 + dir_r * rad0, pt0);
                            const bool ok1 = project_3d(p1 + dir_r * rad1, pt1);
                            if (ok0 && okp0) ui.line(prev0.x, prev0.y, pt0.x, pt0.y, lw, ecol);
                            if (ok1 && okp1) ui.line(prev1.x, prev1.y, pt1.x, pt1.y, lw * 0.72f, fcol);
                            if ((s % 6) == 0 && ok0 && ok1) ui.line(pt0.x, pt0.y, pt1.x, pt1.y, lw * 0.72f, fcol);
                            prev0 = pt0; okp0 = ok0;
                            prev1 = pt1; okp1 = ok1;
                        }
                    } else if (e.emitter->cfg.shape == physics::EmitterShape::Box) {
                        Vec3 bc[8];
                        Vec2 sc2[8]{};
                        bool ok[8]{};
                        for (int ci = 0; ci < 8; ++ci) {
                            const f32 sx = (ci & 1) ? ext.x : -ext.x;
                            const f32 sy = (ci & 2) ? ext.y : -ext.y;
                            const f32 sz = (ci & 4) ? ext.z : -ext.z;
                            bc[ci] = p0 + rgt * sx + upv * sy + fwd * sz;
                            ok[ci] = project_3d(bc[ci], sc2[ci]);
                        }
                        static constexpr int kEdges[12][2] = {
                            {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7}
                        };
                        for (const auto& ed : kEdges) {
                            if (ok[ed[0]] && ok[ed[1]]) {
                                ui.line(sc2[ed[0]].x, sc2[ed[0]].y, sc2[ed[1]].x, sc2[ed[1]].y, lw, ecol);
                            }
                        }
                    } else {
                        // Ring / Sphere / Cone / Point circular emitter footprint
                        const f32 rad = (e.emitter->cfg.shape == physics::EmitterShape::Point) ? 0.25f : ext.x;
                        constexpr int kSegs = 24;
                        Vec2 prev{}; bool prev_ok = false;
                        for (int s = 0; s <= kSegs; ++s) {
                            const f32 ang = (static_cast<f32>(s) / kSegs) * 2.0f * math::kPi;
                            const Vec3 wp = p0 + (rgt * std::cos(ang) + fwd * std::sin(ang)) * rad;
                            Vec2 pt{}; const bool ok = project_3d(wp, pt);
                            if (ok && prev_ok) ui.line(prev.x, prev.y, pt.x, pt.y, lw, ecol);
                            prev = pt; prev_ok = ok;
                        }
                        if (e.emitter->cfg.shape == physics::EmitterShape::Sphere) {
                            prev_ok = false;
                            for (int s = 0; s <= kSegs; ++s) {
                                const f32 ang = (static_cast<f32>(s) / kSegs) * 2.0f * math::kPi;
                                const Vec3 wp = p0 + (rgt * std::cos(ang) + upv * std::sin(ang)) * rad;
                                Vec2 pt{}; const bool ok = project_3d(wp, pt);
                                if (ok && prev_ok) ui.line(prev.x, prev.y, pt.x, pt.y, lw * 0.85f, ecol);
                                prev = pt; prev_ok = ok;
                            }
                        }
                    }
                    // Launch direction arrow along local -Y (pouring axis)
                    const Vec3 launch_dir = upv * -1.0f;
                    const Vec3 a0 = p0;
                    const Vec3 a1 = p0 + launch_dir * std::clamp(0.75f + e.emitter->cfg.initial_speed * 0.14f, 0.75f, 2.2f);
                    const Vec3 al = a1 - launch_dir * 0.26f - rgt * 0.16f;
                    const Vec3 ar = a1 - launch_dir * 0.26f + rgt * 0.16f;
                    Vec2 s0{}, s1{}, sl{}, sr{};
                    if (project_3d(a0, s0) && project_3d(a1, s1)) {
                        ui.line(s0.x, s0.y, s1.x, s1.y, 2.6f * sc, ecol);
                        if (project_3d(al, sl) && project_3d(ar, sr)) {
                            ui.triangle(s1.x, s1.y, sl.x, sl.y, sr.x, sr.y, ecol);
                        }
                    }
                    // Optional Force Field ring marker (Attractor / Repulsor / Vortex / Wind / Turbulence)
                    if (is_sel && e.emitter->cfg.field_type != physics::EmitterFieldType::None) {
                        const Vec3 fc = p0 + rgt * e.emitter->cfg.field_offset.x
                                           + upv * e.emitter->cfg.field_offset.y
                                           + fwd * e.emitter->cfg.field_offset.z;
                        const Vec4 fcol{1.00f, 0.44f, 0.82f, 0.85f};
                        constexpr int kFSegs = 20;
                        Vec2 fp{}; bool fp_ok = false;
                        for (int s = 0; s <= kFSegs; ++s) {
                            const f32 ang = (static_cast<f32>(s) / kFSegs) * 2.0f * math::kPi;
                            const Vec3 wp = fc + Vec3{std::cos(ang), 0.0f, std::sin(ang)} * 0.55f;
                            Vec2 pt{}; const bool ok = project_3d(wp, pt);
                            if (ok && fp_ok) ui.line(fp.x, fp.y, pt.x, pt.y, 1.8f * sc, fcol);
                            fp = pt; fp_ok = ok;
                        }
                    }
                    // Live Force Target tether lines for Objects linked via Forces -> Include/Exclude!
                    if (is_sel && !e.emitter->force_object_guids.empty()) {
                        const Vec4 tcol = e.emitter->cfg.force_include_mode
                            ? Vec4{0.34f, 0.88f, 1.00f, 0.88f}
                            : Vec4{1.00f, 0.42f, 0.36f, 0.82f};
                        Vec2 sp0{};
                        if (project_3d(p0, sp0)) {
                            for (u64 tg : e.emitter->force_object_guids) {
                                for (const auto& o : entities) {
                                    if (o.guid == tg && o.visible) {
                                        Vec2 spt{};
                                        if (project_3d(o.position, spt)) {
                                            ui.line(sp0.x, sp0.y, spt.x, spt.y, 1.6f * sc, tcol);
                                            ui.circle_filled(spt.x, spt.y, 4.0f * sc, tcol, 10);
                                        }
                                        break;
                                    }
                                }
                            }
                        }
                    }
                } else if (e.kind == EntityKind::Disintegrator) {
                    // Clean Houdini/C4D Sweeping Effector Box wireframe (white/cyan double frame + wind arrow!)
                    if (const auto* sys = find_disintegrator(e.guid)) {
                        Vec3 bc_ctr{}, bc_he{};
                        sys->compute_effector_box(e.position, e.orientation(), e.scale, bc_ctr, bc_he);
                        const Vec3 rgt = e.right_dir(), upv = e.up_dir(), fwd = e.forward_dir();
                        const Vec4 wcol = is_sel ? Vec4{0.92f, 0.96f, 1.00f, 0.92f} : Vec4{0.68f, 0.78f, 0.88f, 0.52f};
                        const f32 lw = (is_sel ? 1.8f : 1.1f) * sc;
                        Vec2 sc2[8]{}; bool ok[8]{};
                        for (int ci = 0; ci < 8; ++ci) {
                            const f32 sx = (ci & 1) ? bc_he.x : -bc_he.x;
                            const f32 sy = (ci & 2) ? bc_he.y : -bc_he.y;
                            const f32 sz = (ci & 4) ? bc_he.z : -bc_he.z;
                            ok[ci] = project_3d(bc_ctr + rgt * sx + upv * sy + fwd * sz, sc2[ci]);
                        }
                        static constexpr int kDEdges[12][2] = {
                            {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7}
                        };
                        for (const auto& ed : kDEdges) {
                            if (ok[ed[0]] && ok[ed[1]]) ui.line(sc2[ed[0]].x, sc2[ed[0]].y, sc2[ed[1]].x, sc2[ed[1]].y, lw, wcol);
                        }
                        // Inner thin concentric guide box (classic C4D/Houdini Field Falloff look!)
                        const Vec4 icol{0.35f, 0.85f, 1.00f, is_sel ? 0.55f : 0.28f};
                        for (int ci = 0; ci < 8; ++ci) {
                            const f32 sx = ((ci & 1) ? bc_he.x : -bc_he.x) * 0.78f;
                            const f32 sy = ((ci & 2) ? bc_he.y : -bc_he.y) * 0.85f;
                            const f32 sz = ((ci & 4) ? bc_he.z : -bc_he.z) * 0.78f;
                            ok[ci] = project_3d(bc_ctr + rgt * sx + upv * sy + fwd * sz, sc2[ci]);
                        }
                        for (const auto& ed : kDEdges) {
                            if (ok[ed[0]] && ok[ed[1]]) ui.line(sc2[ed[0]].x, sc2[ed[0]].y, sc2[ed[1]].x, sc2[ed[1]].y, lw * 0.75f, icol);
                        }
                    }
                }
            }
            if (viewport_layout != ViewportLayout::Single) {
                ui.pop_clip();
            }
        }

        // ---- 0C. NOVA PHYSICS POUR / BRUSH TOOL (Paint live Jolt Rigid Bodies directly onto surfaces!)
        bool rigid_brush_active = false;
        rigid_brush_hover_valid_ = false;
        if (editor_mode && !mesh_edit.active && !pose_ui_.active && !terrain_sculpt_.active &&
            selected >= 0 && selected < static_cast<int>(entities.size())) {
            auto& eb = entities[static_cast<usize>(selected)];
            if (eb.visible && eb.kind == EntityKind::RigidEmitter && eb.emitter->brush_mode) {
                rigid_brush_active = true;
                if (input.was_pressed(platform::Key::Escape)) {
                    eb.emitter->brush_mode = false;
                    rigid_brush_active = false;
                    toast("Physics Brush: OFF");
                }
            }
        }
        if (rigid_brush_active) {
            auto& eb = entities[static_cast<usize>(selected)];
            const bool inside_vp_b = (mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h);
            if (inside_vp_b && !pointer_over_ui_) {
                Vec3 ro, rd;
                screen_ray(mx, my, ro, rd);
                bool got_hit = false;
                if (physics_world_dirty_ || (rigid_world_.bodies().empty() && !entities.empty())) {
                    rebuild_rigid_body_world();
                }
                if (const auto hit = rigid_world_.raycast(ro, rd, 120.0f, physics::kLayerStatic | physics::kLayerDynamic, true)) {
                    rigid_brush_hit_pos_ = hit->point;
                    rigid_brush_hit_normal_ = hit->normal;
                    got_hit = true;
                } else if (std::abs(rd.y) > 1e-4f) {
                    const f32 plane_y = has_terrain_ground() ? ground_height_at(ro.x, ro.z) : 0.0f;
                    const f32 t = (plane_y - ro.y) / rd.y;
                    if (t > 0.1f && t < 120.0f) {
                        rigid_brush_hit_pos_ = ro + rd * t;
                        if (has_terrain_ground()) rigid_brush_hit_pos_.y = ground_height_at(rigid_brush_hit_pos_.x, rigid_brush_hit_pos_.z);
                        rigid_brush_hit_normal_ = {0.0f, 1.0f, 0.0f};
                        got_hit = true;
                    }
                }
                rigid_brush_hover_valid_ = got_hit;
                if (got_hit) {
                    // Draw glowing 3D Brush reticle ring & drop-height indicator on target surface!
                    const Vec3 nrm = math::normalize(rigid_brush_hit_normal_);
                    const Vec3 ref = (std::abs(nrm.y) < 0.92f) ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
                    const Vec3 t1 = math::normalize(math::cross(ref, nrm));
                    const Vec3 t2 = math::cross(nrm, t1);
                    const f32 brad = std::max(0.12f, eb.emitter->brush_radius);
                    const Vec4 bcol = lmb_down ? Vec4{0.24f, 1.00f, 0.68f, 0.98f} : Vec4{0.18f, 0.92f, 1.00f, 0.92f};
                    constexpr int kBSegs = 28;
                    Vec2 prev{}; bool prev_ok = false;
                    for (int s = 0; s <= kBSegs; ++s) {
                        const f32 ang = (static_cast<f32>(s) / kBSegs) * 2.0f * math::kPi;
                        const Vec3 wp = rigid_brush_hit_pos_ + nrm * 0.02f + (t1 * std::cos(ang) + t2 * std::sin(ang)) * brad;
                        Vec2 pt{}; const bool ok = project_3d(wp, pt);
                        if (ok && prev_ok) ui.line(prev.x, prev.y, pt.x, pt.y, 2.4f * sc, bcol);
                        prev = pt; prev_ok = ok;
                    }
                    Vec2 p_bot{}, p_top{};
                    const Vec3 drop_ctr = rigid_brush_hit_pos_ + nrm * std::max(0.25f, eb.emitter->brush_drop_height);
                    if (project_3d(rigid_brush_hit_pos_, p_bot) && project_3d(drop_ctr, p_top)) {
                        ui.line(p_bot.x, p_bot.y, p_top.x, p_top.y, 1.8f * sc, {bcol.x, bcol.y, bcol.z, 0.65f});
                        ui.rect_rounded(p_top.x - 4 * sc, p_top.y - 4 * sc, 8 * sc, 8 * sc, 4 * sc, bcol, {0, 0, 0, 0}, 0);
                    }
                    // Paint / Pour live Jolt bodies while LMB is held!
                    if (lmb_down) {
                        (void)resolve_emitter_mesh(eb, world);
                        if (eb.emitter->color_variation) ensure_rigid_emitter_palettes(world);
                        sync_emitter_variant_specs(eb);
                        auto& em = get_or_create_rigid_emitter(eb);
                        em.set_playback(false);
                        em.config() = eb.emitter->cfg;
                        const f32 paint_rate = std::max(6.0f, eb.emitter->cfg.rate);
                        rigid_brush_accum_ += paint_rate * dt;
                        u32 painted = 0u;
                        static u32 brush_rng = 0xB12054u;
                        auto brnd = [&]() noexcept -> f32 {
                            brush_rng = brush_rng * 1664525u + 1013904223u;
                            return static_cast<f32>((brush_rng >> 8u) & 0xFFFFFFu) / static_cast<f32>(0xFFFFFFu);
                        };
                        while (rigid_brush_accum_ >= 1.0f && painted < 8u) {
                            rigid_brush_accum_ -= 1.0f;
                            const f32 r = std::sqrt(brnd()) * brad;
                            const f32 ang = brnd() * 2.0f * math::kPi;
                            const Vec3 sp = drop_ctr + (t1 * std::cos(ang) + t2 * std::sin(ang)) * r;
                            if (em.spawn_at_world_point(rigid_world_, sp, nrm * -1.0f, 1.2f)) {
                                ++painted;
                            }
                        }
                        physics_sim_in_editor_ = true;
                    } else {
                        rigid_brush_accum_ = 1.0f; // instant drop on first click!
                    }
                }
            }
        }

        // ---- 1. 3D SELECTION WIREFRAME & INTERACTIVE MOVE / ROTATE / SCALE GIZMO (drawn behind panels!)
        if (!editor_mode || mesh_edit.active || pose_ui_.active || terrain_sculpt_.active || rigid_brush_active || inspect_sky || inspect_camera ||
            selected < 0 || selected >= static_cast<int>(entities.size()) || !entities[static_cast<usize>(selected)].visible) {
            modal_transform_active_ = false;
            modal_transform_req_start_ = false;
        }
        if (editor_mode && !mesh_edit.active && !pose_ui_.active && !terrain_sculpt_.active && !rigid_brush_active && !inspect_sky && !inspect_camera && selected >= 0 && selected < static_cast<int>(entities.size()) &&
            entities[static_cast<usize>(selected)].visible) {
            if (viewport_layout != ViewportLayout::Single) {
                ui.push_clip(m_x, m_y, m_w, m_h);
            }
            CraftEntity& ent = entities[static_cast<usize>(selected)];
            const Vec3 center = ent.world_center();

            // Selected mesh receives a smooth soft GPU silhouette glow in WorldRenderer;
            // keep only the 3D RGB Transform Gizmo overlay here (no rigid AABB cage).
            const bool editable_ent = (clay_scene || !ent.is_static_village) && ent.kind != EntityKind::Terrain;
            if (!editable_ent || ent.locked) {
                modal_transform_active_ = false;
                modal_transform_req_start_ = false;
            }

            // Draw & interact with 3D RGB Transform Gizmo (for unlocked movable objects)
            Vec2 origin_px{};
            if (editable_ent && !ent.locked && project_3d(center, origin_px)) {
                const f32 cam_dist = std::max(1.2f, math::length(cam.position - center));
                const f32 fov_k = std::tan(std::clamp(cam.fov_y, 0.05f, 2.2f) * 0.5f) / std::tan(math::radians(68.0f) * 0.5f);
                const f32 gizmo_len = cam_dist * 0.16f * fov_k;
                // Scale mode uses LOCAL entity axes (like Unreal/Blender) so Red X / Green Y / Blue Z
                // ALWAYS match the exact direction the object/light scales even when rotated!
                Vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
                if (gizmo_mode == GizmoMode::Scale) {
                    const Mat4 lrot = math::to_mat4(ent.orientation());
                    axes[0] = math::normalize(Vec3{lrot.m[0][0], lrot.m[0][1], lrot.m[0][2]});
                    axes[1] = math::normalize(Vec3{lrot.m[1][0], lrot.m[1][1], lrot.m[1][2]});
                    axes[2] = math::normalize(Vec3{lrot.m[2][0], lrot.m[2][1], lrot.m[2][2]});
                }
                const Vec4 cols[3] = {
                    {0.96f, 0.28f, 0.30f, 0.96f}, // X Red
                    {0.28f, 0.60f, 0.98f, 0.96f}, // internal y = UI Z (up): Blue
                    {0.26f, 0.88f, 0.44f, 0.96f}, // internal z = UI Y (depth): Green
                };
                const char* axis_lbl[3] = {"X", "Z", "Y"};   // Z-up display convention

                const bool inside_vp_gizmo = (mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h);
                int hovered_axis = -1;
                f32 best_axis_dist = 18.0f * sc;
                // Center Uniform Scale handle (drag white center sphere in Scale mode to scale XYZ together!)
                if (gizmo_mode == GizmoMode::Scale && !modal_transform_active_ && !pointer_over_ui_ && inside_vp_gizmo) {
                    const f32 cdist = std::hypot(mx - origin_px.x, my - origin_px.y);
                    if (cdist <= 13.0f * sc) {
                        hovered_axis = 3;
                        best_axis_dist = cdist;
                    }
                }
                Vec2 tips[3]{};
                bool tip_vis[3]{};
                f32 ring_hit_ang[3]{};
                for (int a = 0; a < 3; ++a) {
                    tip_vis[a] = project_3d(center + axes[a] * gizmo_len, tips[a]);
                    // Rotate mode grabs the rings only (UE): the axis stems are not handles there.
                    if (gizmo_mode != GizmoMode::Rotate && !modal_transform_active_ && hovered_axis != 3 && tip_vis[a] && !pointer_over_ui_ && inside_vp_gizmo) {
                        // Exact closest-axis point-to-segment distance for crisp gizmo hit-testing
                        const Vec2 ab{tips[a].x - origin_px.x, tips[a].y - origin_px.y};
                        const f32 ab2 = ab.x * ab.x + ab.y * ab.y;
                        const f32 t = ab2 > 1.0f ? std::clamp(((mx - origin_px.x) * ab.x + (my - origin_px.y) * ab.y) / ab2, 0.0f, 1.15f) : 0.0f;
                        const f32 px = origin_px.x + ab.x * t, py = origin_px.y + ab.y * t;
                        const f32 dist_px = std::hypot(mx - px, my - py);
                        if (dist_px < best_axis_dist) {
                            best_axis_dist = dist_px;
                            hovered_axis = a;
                        }
                    }
                    // In Rotate mode, also hit-test the actual 3D circular RGB rings!
                    if (gizmo_mode == GizmoMode::Rotate && !modal_transform_active_ && !pointer_over_ui_ && inside_vp_gizmo) {
                        const Vec3 u_ax = (a == 0) ? Vec3{0, 1, 0} : (a == 1 ? Vec3{1, 0, 0} : Vec3{1, 0, 0});
                        const Vec3 v_ax = (a == 0) ? Vec3{0, 0, 1} : (a == 1 ? Vec3{0, 0, 1} : Vec3{0, 1, 0});
                        constexpr int kHitSegs = 24;
                        Vec2 prev_r{};
                        bool prev_ok = false;
                        for (int s = 0; s <= kHitSegs; ++s) {
                            const f32 ang = (static_cast<f32>(s) / kHitSegs) * 2.0f * math::kPi;
                            const Vec3 wp = center + (u_ax * std::cos(ang) + v_ax * std::sin(ang)) * (gizmo_len * 0.82f);
                            Vec2 pt{};
                            const bool ok = project_3d(wp, pt);
                            if (ok && prev_ok) {
                                const Vec2 ab{pt.x - prev_r.x, pt.y - prev_r.y};
                                const f32 ab2 = ab.x * ab.x + ab.y * ab.y;
                                const f32 t = ab2 > 1e-2f ? std::clamp(((mx - prev_r.x) * ab.x + (my - prev_r.y) * ab.y) / ab2, 0.0f, 1.0f) : 0.0f;
                                const f32 rdist = std::hypot(mx - (prev_r.x + ab.x * t), my - (prev_r.y + ab.y * t));
                                if (rdist < std::min(14.0f * sc, best_axis_dist)) {
                                    best_axis_dist = rdist;
                                    hovered_axis = a;
                                    ring_hit_ang[a] = ((static_cast<f32>(s - 1) + t) / kHitSegs) * 2.0f * math::kPi;
                                }
                            }
                            prev_r = pt;
                            prev_ok = ok;
                        }
                    }
                }

                auto freeze_transform_start = [&]() {
                    gizmo_start_mouse_ = {mx, my};
                    gizmo_start_pos_ = ent.position;
                    gizmo_start_center_ = center;
                    gizmo_start_rot_ = ent.rotation_deg;
                    gizmo_start_quat_ = ent.orientation();
                    gizmo_start_was_quat_ = ent.quat_is_current();
                    gizmo_start_scale_ = ent.scale;
                    gizmo_start_light_radius_ = ent.light->radius;
                    gizmo_start_light_height_ = ent.light->height;
                    gizmo_live_value_ = 0.0f;
                    gizmo_multi_starts_.clear();
                    if (multi_selected_.size() > 1u && multi_selected_.contains(selected)) {
                        for (int midx : multi_selected_) {
                            if (midx >= 0 && midx < static_cast<int>(entities.size())) {
                                gizmo_multi_starts_[midx] = entities[static_cast<usize>(midx)].position;
                            }
                        }
                    }
                };

                auto restore_transform_start = [&]() {
                    ent.position = gizmo_start_pos_;
                    if (gizmo_start_was_quat_) {
                        ent.set_orientation(gizmo_start_quat_);
                    } else {
                        ent.rotation_deg = gizmo_start_rot_;
                        ent.use_quat_rotation = false;
                    }
                    ent.scale = gizmo_start_scale_;
                    ent.light->radius = gizmo_start_light_radius_;
                    ent.light->height = gizmo_start_light_height_;
                    for (const auto& [midx, mstart] : gizmo_multi_starts_) {
                        if (midx == selected || midx < 0 || midx >= static_cast<int>(entities.size())) continue;
                        auto& me = entities[static_cast<usize>(midx)];
                        if (!me.locked) {
                            me.position = mstart;
                            sync_group_transform(me);
                        }
                    }
                    sync_group_transform(ent);
                };

                auto axis_screen_dir = [&](int ax) -> Vec2 {
                    if (ax >= 0 && ax < 3 && tip_vis[ax]) {
                        const Vec2 sd{tips[ax].x - origin_px.x, tips[ax].y - origin_px.y};
                        const f32 sl = std::hypot(sd.x, sd.y);
                        if (sl > 10.0f) return {sd.x / sl, sd.y / sl};
                    }
                    // Uniform / plane / foreshortened axis: drag right/up = grow, left/down = shrink
                    return {0.7071f, -0.7071f};
                };

                auto apply_scale_transform = [&](int a, u8 lk, bool plane_lock, f32 drag_px) {
                    const f32 sens = (shift ? 0.30f : 0.90f);
                    const f32 factor = std::exp(std::clamp((drag_px / std::max(80.0f * sc, 24.0f)) * sens, -4.5f, 4.5f));
                    const bool is_uniform = (a == 3);
                    if (ent.kind == EntityKind::PointLight) {
                        // Physical Light Scaling: resize actual light_radius / light_height instead of squashing the bulb mesh!
                        if (ent.light->type == renderer::LightType::Rect) {
                            const bool do_uniform = is_uniform || plane_lock || (a == 2);
                            if (do_uniform) {
                                const f32 r_new = std::clamp(snap_scale_value(gizmo_start_light_radius_, gizmo_start_light_radius_ * factor), 0.05f, 30.0f);
                                const f32 k = r_new / std::max(gizmo_start_light_radius_, 1e-4f);
                                ent.light->radius = r_new;
                                ent.light->height = std::clamp(gizmo_start_light_height_ * k, 0.05f, 30.0f);
                                gizmo_live_value_ = r_new;
                            } else if (a == 0) {
                                ent.light->radius = std::clamp(snap_scale_value(gizmo_start_light_radius_, gizmo_start_light_radius_ * factor), 0.05f, 30.0f);
                                ent.light->height = gizmo_start_light_height_;
                                gizmo_live_value_ = ent.light->radius;
                            } else {
                                ent.light->radius = gizmo_start_light_radius_;
                                ent.light->height = std::clamp(snap_scale_value(gizmo_start_light_height_, gizmo_start_light_height_ * factor), 0.05f, 30.0f);
                                gizmo_live_value_ = ent.light->height;
                            }
                            ent.scale = {std::clamp(ent.light->radius, 0.12f, 12.0f),
                                         std::clamp(ent.light->height, 0.12f, 12.0f), 0.12f};
                        } else {
                            // Point / Spot: always resize physical light_radius uniformly (never squash bulb into a pancake!)
                            const f32 r_start = std::max(gizmo_start_light_radius_, 0.05f);
                            const f32 r_new = std::clamp(snap_scale_value(r_start, r_start * factor), 0.02f, 25.0f);
                            ent.light->radius = r_new;
                            const f32 vis_s = std::clamp(r_new / 0.16f, 0.25f, 12.0f);
                            ent.scale = {vis_s, vis_s, vis_s};
                            gizmo_live_value_ = r_new;
                        }
                        world.invalidate_shadows();
                    } else {
                        const f32 base = (is_uniform || plane_lock) ? gizmo_start_scale_.x
                                       : ((a == 0) ? gizmo_start_scale_.x : (a == 1 ? gizmo_start_scale_.y : gizmo_start_scale_.z));
                        const f32 v_new = std::clamp(snap_scale_value(base, base * factor), 0.01f, 500.0f);
                        if (plane_lock) {
                            // Two locked axes (Shift+X/Y/Z): scale those two together, leave the third untouched.
                            ent.scale = gizmo_start_scale_;
                            const f32 fk = v_new / std::max(base, 1e-4f);
                            if (lk & 1) ent.scale.x = std::clamp(gizmo_start_scale_.x * fk, 0.01f, 500.0f);
                            if (lk & 2) ent.scale.y = std::clamp(gizmo_start_scale_.y * fk, 0.01f, 500.0f);
                            if (lk & 4) ent.scale.z = std::clamp(gizmo_start_scale_.z * fk, 0.01f, 500.0f);
                            gizmo_live_value_ = fk;
                        } else if (is_uniform) {
                            // Center Uniform Handle or XYZ Dynamic Scale: scale all 3 axes proportionally.
                            const f32 k = v_new / std::max(base, 1e-4f);
                            ent.scale = {std::clamp(gizmo_start_scale_.x * k, 0.01f, 500.0f),
                                         std::clamp(gizmo_start_scale_.y * k, 0.01f, 500.0f),
                                         std::clamp(gizmo_start_scale_.z * k, 0.01f, 500.0f)};
                            gizmo_live_value_ = v_new;
                        } else {
                            // Single axis (Red X / Green Y / Blue Z or R+X / R+Y / R+Z): scale strictly that axis!
                            ent.scale = gizmo_start_scale_;
                            if (a == 0) ent.scale.x = v_new;
                            if (a == 1) ent.scale.y = v_new;
                            if (a == 2) ent.scale.z = v_new;
                            gizmo_live_value_ = v_new;
                        }
                        if (ent.has_collider) physics_scale_dirty_pending_ = true;
                    }
                };

                bool modal_just_closed = false;
                // Launch Dynamic Modal Transform (R+X/Y/Z, W+X/Y/Z, E+X/Y/Z, Shift+X/Y/Z)!
                if (modal_transform_req_start_) {
                    modal_transform_req_start_ = false;
                    const char* gverb = (gizmo_mode == GizmoMode::Move) ? "Move "
                                      : (gizmo_mode == GizmoMode::Rotate) ? "Rotate " : "Scale ";
                    push_undo(std::string(gverb) + ent.name);
                    freeze_transform_start();
                    modal_transform_active_ = true;
                    modal_transform_axis_mask_ = modal_transform_req_mask_;
                    modal_transform_ent_ = selected;
                    modal_transform_reset_needed_ = false;
                    axis_lock_mask_ = 0;
                    active_gizmo_axis_ = -1;
                }

                // Active Dynamic Modal Transform loop (live mouse tracking, X/Y/Z live switch, LMB/Enter confirm, RMB/Esc cancel!)
                if (modal_transform_active_) {
                    if (modal_transform_ent_ != selected) {
                        modal_transform_active_ = false;
                    } else if (input.was_pressed(platform::MouseButton::Right) || input.was_pressed(platform::Key::Escape)) {
                        restore_transform_start();
                        world.invalidate_contact_ao();
                        if (ent.kind == EntityKind::PointLight) world.invalidate_shadows();
                        modal_transform_active_ = false;
                        modal_transform_axis_mask_ = 0;
                        axis_lock_mask_ = 0;
                        rmb_click_candidate_ = false;
                        pointer_over_ui_ = true;
                        modal_just_closed = true;
                        if (physics_scale_dirty_pending_) {
                            physics_scale_dirty_pending_ = false;
                            physics_world_dirty_ = true;
                        }
                        toast("Transform cancelled");
                    } else if (lmb_press || input.was_pressed(platform::Key::Enter) || input.was_pressed(platform::Key::Space)) {
                        modal_transform_active_ = false;
                        modal_transform_axis_mask_ = 0;
                        axis_lock_mask_ = 0;
                        pointer_over_ui_ = true;
                        modal_just_closed = true;
                        if (physics_scale_dirty_pending_) {
                            physics_scale_dirty_pending_ = false;
                            physics_world_dirty_ = true;
                        }
                        toast("Transform confirmed");
                    } else {
                        pointer_over_ui_ = true; // isolate live dynamic transform from selection/hover
                        if (modal_transform_reset_needed_) {
                            restore_transform_start();
                            modal_transform_reset_needed_ = false;
                        }
                        const u8 lk = modal_transform_axis_mask_;
                        const int lk_n = (lk & 1) + ((lk >> 1) & 1) + ((lk >> 2) & 1);
                        const bool plane_lock = (lk_n == 2);
                        const int a = (lk_n == 1) ? ((lk & 1) ? 0 : ((lk & 2) ? 1 : 2)) : 3;
                        const Vec2 sdir = axis_screen_dir(a);
                        const f32 drag_px = (mx - gizmo_start_mouse_.x) * sdir.x +
                                            (my - gizmo_start_mouse_.y) * sdir.y;

                        if (gizmo_mode == GizmoMode::Scale) {
                            apply_scale_transform(a, lk, plane_lock, drag_px);
                        } else if (gizmo_mode == GizmoMode::Move) {
                            Vec3 move_vec{0.0f, 0.0f, 0.0f};
                            if (lk_n == 1) {
                                const f32 world_per_px = (2.0f * cam_dist * std::tan(cam.fov_y * 0.5f)) / std::max(m_h, 1.0f);
                                f32 delta = drag_px * world_per_px;
                                Vec3 r0, d0, ro, rd;
                                f32 t0 = 0.0f, s0 = 0.0f, t1 = 0.0f, s1 = 0.0f;
                                screen_ray(gizmo_start_mouse_.x, gizmo_start_mouse_.y, r0, d0);
                                screen_ray(mx, my, ro, rd);
                                if (ray_closest_axis_t(r0, d0, gizmo_start_center_, axes[a], t0, s0) &&
                                    ray_closest_axis_t(ro, rd, gizmo_start_center_, axes[a], t1, s1)) {
                                    const f32 ray_delta = t1 - t0;
                                    const f32 max_reach = std::max(45.0f, cam_dist * 6.0f);
                                    if (std::abs(ray_delta) <= max_reach) delta = ray_delta;
                                }
                                if (shift) delta *= 0.25f;
                                if (snap_enabled) {
                                    const f32 start_c = (a == 0) ? gizmo_start_pos_.x : (a == 1 ? gizmo_start_pos_.y : gizmo_start_pos_.z);
                                    delta = snap_move_coord(start_c + delta) - start_c;
                                }
                                delta = resolve_surface_snap_axis(selected, a, gizmo_start_pos_, delta, alt);
                                move_vec = axes[a] * delta;
                                gizmo_live_value_ = delta;
                            } else {
                                const Vec3 pn = plane_lock
                                    ? axes[!(lk & 1) ? 0 : (!(lk & 2) ? 1 : 2)]
                                    : math::normalize(cam.target - cam.position);
                                auto plane_hit = [&](const Vec3& o, const Vec3& d, Vec3& out) {
                                    const f32 dn = math::dot(d, pn);
                                    if (std::abs(dn) < 1e-4f) return false;
                                    const f32 t = math::dot(gizmo_start_center_ - o, pn) / dn;
                                    if (t < 0.0f) return false;
                                    out = o + d * t;
                                    return true;
                                };
                                Vec3 ra, da, rb, db, h0{}, h1{};
                                screen_ray(gizmo_start_mouse_.x, gizmo_start_mouse_.y, ra, da);
                                screen_ray(mx, my, rb, db);
                                if (plane_hit(ra, da, h0) && plane_hit(rb, db, h1)) {
                                    Vec3 pv = h1 - h0;
                                    if (plane_lock) pv = pv - pn * math::dot(pv, pn);
                                    const f32 max_reach = std::max(45.0f, cam_dist * 6.0f);
                                    if (math::length(pv) > max_reach) pv = pv * (max_reach / math::length(pv));
                                    if (shift) pv = pv * 0.25f;
                                    if (snap_enabled) {
                                        if (!plane_lock || (lk & 1)) pv.x = snap_move_coord(gizmo_start_pos_.x + pv.x) - gizmo_start_pos_.x;
                                        if (!plane_lock || (lk & 2)) pv.y = snap_move_coord(gizmo_start_pos_.y + pv.y) - gizmo_start_pos_.y;
                                        if (!plane_lock || (lk & 4)) pv.z = snap_move_coord(gizmo_start_pos_.z + pv.z) - gizmo_start_pos_.z;
                                    }
                                    Vec3 step_pos = gizmo_start_pos_;
                                    if ((!plane_lock || (lk & 1)) && std::abs(pv.x) > 1e-6f) { pv.x = resolve_surface_snap_axis(selected, 0, step_pos, pv.x, alt); step_pos.x += pv.x; }
                                    if ((!plane_lock || (lk & 4)) && std::abs(pv.z) > 1e-6f) { pv.z = resolve_surface_snap_axis(selected, 2, step_pos, pv.z, alt); step_pos.z += pv.z; }
                                    if ((!plane_lock || (lk & 2)) && std::abs(pv.y) > 1e-6f) { pv.y = resolve_surface_snap_axis(selected, 1, step_pos, pv.y, alt); step_pos.y += pv.y; }
                                    move_vec = pv;
                                    gizmo_live_value_ = math::length(pv);
                                }
                            }
                            ent.position = gizmo_start_pos_ + move_vec;
                            for (const auto& [midx, mstart] : gizmo_multi_starts_) {
                                if (midx == selected || midx < 0 || midx >= static_cast<int>(entities.size())) continue;
                                auto& me = entities[static_cast<usize>(midx)];
                                if (!me.locked) {
                                    me.position = mstart + move_vec;
                                    sync_group_transform(me);
                                }
                            }
                        } else if (gizmo_mode == GizmoMode::Rotate) {
                            const int rot_ax = (lk_n == 1) ? a : 1; // default to vertical Z (internal y) if unconstrained
                            f32 deg = (mx - gizmo_start_mouse_.x) * (shift ? 0.12f : 0.48f);
                            deg = snap_rotation_deg(deg, ctrl);
                            gizmo_live_value_ = deg;
                            rotate_entity_world(ent, gizmo_start_rot_, gizmo_start_quat_, gizmo_start_was_quat_, rot_ax, deg);
                        }
                        sync_group_transform(ent);
                        world.invalidate_contact_ao();

                        // Draw glowing 3D infinite axis guide line(s) + rubber-band cursor tether!
                        const f32 guide_span = std::max(8.0f, cam_dist * 3.5f);
                        for (int ga = 0; ga < 3; ++ga) {
                            if (lk != 0 && ((lk & (1u << ga)) == 0)) continue;
                            if (lk == 0 && gizmo_mode != GizmoMode::Scale) continue;
                            const Vec4 gcol = (lk == 0) ? Vec4{1.0f, 0.95f, 0.45f, 0.35f}
                                                        : Vec4{cols[ga].x, cols[ga].y, cols[ga].z, 0.72f};
                            constexpr int kGuideSegs = 20;
                            Vec2 prev_g{};
                            bool prev_gok = false;
                            for (int gs = 0; gs <= kGuideSegs; ++gs) {
                                const f32 u = (static_cast<f32>(gs) / kGuideSegs) * 2.0f - 1.0f;
                                Vec2 gpt{};
                                const bool gok = project_3d(gizmo_start_center_ + axes[ga] * (u * guide_span), gpt);
                                if (gok && prev_gok) {
                                    ui.line(prev_g.x, prev_g.y, gpt.x, gpt.y, (lk == 0 ? 1.2f : 2.0f) * sc, gcol);
                                }
                                prev_g = gpt;
                                prev_gok = gok;
                            }
                        }
                        ui.line(origin_px.x, origin_px.y, mx, my, 1.4f * sc, Vec4{1.0f, 0.96f, 0.65f, 0.65f});
                    }
                }

                // Start gizmo drag — freeze ALL reference frames at lmb_press (zero feedback loop!)
                if (!modal_transform_active_ && !modal_just_closed && lmb_press && !lmb_dbl && hovered_axis >= 0 && !pointer_over_ui_) {
                    const char* gverb = (gizmo_mode == GizmoMode::Move) ? "Move "
                                      : (gizmo_mode == GizmoMode::Rotate) ? "Rotate " : "Scale ";
                    push_undo(std::string(gverb) + ent.name);
                    // Clicking a specific gizmo handle clears any stale keyboard axis lock so X always drags X!
                    axis_lock_mask_ = 0;
                    active_gizmo_axis_ = hovered_axis;
                    freeze_transform_start();
                    if (gizmo_mode == GizmoMode::Rotate) {
                        // UE-style ring drag: the cursor moves along the ring's screen tangent at the grabbed point,
                        // so the ring follows the mouse whether it faces the camera or is seen edge-on.
                        const int ha = hovered_axis;
                        const Vec3 u_ax = (ha == 0) ? Vec3{0, 1, 0} : (ha == 1 ? Vec3{1, 0, 0} : Vec3{1, 0, 0});
                        const Vec3 v_ax = (ha == 0) ? Vec3{0, 0, 1} : (ha == 1 ? Vec3{0, 0, 1} : Vec3{0, 1, 0});
                        const f32 ring_r3 = gizmo_len * 0.82f;
                        const Vec3 radial = u_ax * std::cos(ring_hit_ang[ha]) + v_ax * std::sin(ring_hit_ang[ha]);
                        const Vec3 tan3 = math::cross(axes[ha], radial); // + rotation direction (right-hand rule)
                        constexpr f32 kEps = 0.05f;
                        Vec2 p0{}, p1{};
                        const bool ok0 = project_3d(center + radial * ring_r3, p0);
                        const bool ok1 = project_3d(center + radial * ring_r3 + tan3 * (ring_r3 * kEps), p1);
                        const Vec2 dtan{p1.x - p0.x, p1.y - p0.y};
                        const f32 dtl = std::hypot(dtan.x, dtan.y);
                        if (ok0 && ok1 && dtl / kEps > 10.0f * sc) {
                            gizmo_rot_tangent_ = {dtan.x / dtl, dtan.y / dtl};
                            gizmo_rot_px_per_rad_ = std::max(dtl / kEps, 45.0f * sc);
                        } else {
                            const Vec2 rr{mx - origin_px.x, my - origin_px.y};
                            const f32 rl = std::max(1.0f, std::hypot(rr.x, rr.y));
                            gizmo_rot_tangent_ = {-rr.y / rl, rr.x / rl};
                            gizmo_rot_px_per_rad_ = 60.0f * sc;
                        }
                    }
                    // Frozen 2D axis direction + scale (for Scale mode and near-parallel grazing fallback)
                    if (hovered_axis == 3) {
                        // Uniform center scale: dragging right/up increases scale, left/down decreases scale
                        gizmo_start_axis_dir_ = {0.7071f, -0.7071f};
                        gizmo_start_world_per_px_ = (2.0f * cam_dist * std::tan(cam.fov_y * 0.5f)) / std::max(m_h, 1.0f);
                        gizmo_use_ray_axis_ = false;
                    } else {
                        const Vec2 sdir{tips[hovered_axis].x - origin_px.x, tips[hovered_axis].y - origin_px.y};
                        const f32 slen = std::hypot(sdir.x, sdir.y);
                        if (slen > 4.0f) {
                            gizmo_start_axis_dir_ = {sdir.x / slen, sdir.y / slen};
                            gizmo_start_world_per_px_ = gizmo_len / std::max(slen, 24.0f * sc);
                        } else {
                            gizmo_start_axis_dir_ = {1.0f, 0.0f};
                            gizmo_start_world_per_px_ = (2.0f * cam_dist * std::tan(cam.fov_y * 0.5f)) / std::max(m_h, 1.0f);
                        }
                        Vec3 ro0, rd0;
                        screen_ray(mx, my, ro0, rd0);
                        f32 s0 = 0.0f;
                        gizmo_use_ray_axis_ = ray_closest_axis_t(
                            ro0, rd0, gizmo_start_center_, axes[hovered_axis], gizmo_start_axis_t_, s0);
                    }
                }

                // Update active gizmo drag (exact 3D ray-axis closest point -> 1:1 cursor glue, NEVER runs away!)
                if (!modal_transform_active_ && active_gizmo_axis_ >= 0 && lmb_down) {
                    // Axis lock: one locked axis overrides the grabbed handle; two locked axes = plane drag.
                    const u8 lk = axis_lock_mask_;
                    const int lk_n = (lk & 1) + ((lk >> 1) & 1) + ((lk >> 2) & 1);
                    const bool plane_lock = (lk_n == 2);
                    int a = active_gizmo_axis_;
                    if (lk_n == 1) a = (lk & 1) ? 0 : ((lk & 2) ? 1 : 2);
                    if (gizmo_mode != GizmoMode::Scale && a >= 3) a = 0;
                    const Vec2 active_dir = (a == active_gizmo_axis_ && !plane_lock) ? gizmo_start_axis_dir_ : axis_screen_dir(plane_lock ? 3 : a);
                    const f32 drag_px = (mx - gizmo_start_mouse_.x) * active_dir.x +
                                        (my - gizmo_start_mouse_.y) * active_dir.y;

                    if (gizmo_mode == GizmoMode::Move) {
                        const f32 fallback_delta = (a == active_gizmo_axis_) ? drag_px * gizmo_start_world_per_px_ : 0.0f;
                        f32 delta = fallback_delta;
                        f32 lock_start_t = gizmo_start_axis_t_;
                        bool lock_use_ray = gizmo_use_ray_axis_;
                        if (a != active_gizmo_axis_) {
                            Vec3 r0, d0; f32 s0 = 0.0f;
                            screen_ray(gizmo_start_mouse_.x, gizmo_start_mouse_.y, r0, d0);
                            lock_use_ray = ray_closest_axis_t(r0, d0, gizmo_start_center_, axes[a], lock_start_t, s0);
                        }
                        if (lock_use_ray) {
                            Vec3 ro, rd;
                            screen_ray(mx, my, ro, rd);
                            f32 t_cur = 0.0f, s_cur = 0.0f;
                            if (ray_closest_axis_t(ro, rd, gizmo_start_center_, axes[a], t_cur, s_cur)) {
                                const f32 ray_delta = t_cur - lock_start_t;
                                const f32 start_dist = std::max(2.0f, math::length(cam.position - gizmo_start_center_));
                                const f32 max_reach = std::max(45.0f, start_dist * 6.0f);
                                if (std::abs(ray_delta) <= max_reach) {
                                    delta = ray_delta;
                                }
                            }
                        }
                        if (shift) delta *= 0.25f; // Shift = fine precision drag
                        if (snap_enabled) {
                            // Grid snap the absolute coordinate along this axis (UE behaviour), not just the delta.
                            const f32 start_c = (a == 0) ? gizmo_start_pos_.x : (a == 1 ? gizmo_start_pos_.y : gizmo_start_pos_.z);
                            delta = snap_move_coord(start_c + delta) - start_c;
                        }
                        // Non-Penetrating Surface Contact Lock (hold Alt to bypass freely!)
                        delta = resolve_surface_snap_axis(selected, a, gizmo_start_pos_, delta, alt);
                        Vec3 move_vec = axes[a] * delta;
                        gizmo_live_value_ = delta;
                        if (plane_lock) {
                            // Plane drag (XY / XZ / YZ): intersect the start + current mouse rays with the plane
                            // through the frozen pivot whose normal is the excluded axis.
                            const int na = !(lk & 1) ? 0 : (!(lk & 2) ? 1 : 2);
                            const Vec3 pn = axes[na];
                            auto plane_hit = [&](const Vec3& o, const Vec3& d, Vec3& out) {
                                const f32 dn = math::dot(d, pn);
                                if (std::abs(dn) < 1e-4f) return false;
                                const f32 t = math::dot(gizmo_start_center_ - o, pn) / dn;
                                if (t < 0.0f) return false;
                                out = o + d * t;
                                return true;
                            };
                            Vec3 ra, da, rb, db, h0{}, h1{};
                            screen_ray(gizmo_start_mouse_.x, gizmo_start_mouse_.y, ra, da);
                            screen_ray(mx, my, rb, db);
                            Vec3 pv{0.0f, 0.0f, 0.0f};
                            if (plane_hit(ra, da, h0) && plane_hit(rb, db, h1)) {
                                pv = h1 - h0;
                                pv = pv - pn * math::dot(pv, pn);
                                const f32 max_reach = std::max(45.0f, math::length(cam.position - gizmo_start_center_) * 6.0f);
                                if (math::length(pv) > max_reach) pv = pv * (max_reach / math::length(pv));
                                if (shift) pv = pv * 0.25f;
                                if (snap_enabled) {
                                    if (lk & 1) pv.x = snap_move_coord(gizmo_start_pos_.x + pv.x) - gizmo_start_pos_.x;
                                    if (lk & 2) pv.y = snap_move_coord(gizmo_start_pos_.y + pv.y) - gizmo_start_pos_.y;
                                    if (lk & 4) pv.z = snap_move_coord(gizmo_start_pos_.z + pv.z) - gizmo_start_pos_.z;
                                }
                                // Non-Penetrating Surface Contact Lock on Plane Drag too (hold Alt to bypass)!
                                Vec3 step_pos = gizmo_start_pos_;
                                if ((lk & 1) && std::abs(pv.x) > 1e-6f) {
                                    pv.x = resolve_surface_snap_axis(selected, 0, step_pos, pv.x, alt);
                                    step_pos.x += pv.x;
                                }
                                if ((lk & 4) && std::abs(pv.z) > 1e-6f) {
                                    pv.z = resolve_surface_snap_axis(selected, 2, step_pos, pv.z, alt);
                                    step_pos.z += pv.z;
                                }
                                if ((lk & 2) && std::abs(pv.y) > 1e-6f) {
                                    pv.y = resolve_surface_snap_axis(selected, 1, step_pos, pv.y, alt);
                                    step_pos.y += pv.y;
                                }
                            }
                            move_vec = pv;
                            gizmo_live_value_ = math::length(pv);
                        }
                        ent.position = gizmo_start_pos_ + move_vec;
                        // Move all Ctrl+Click multi-selected objects cleanly together!
                        for (const auto& [midx, mstart] : gizmo_multi_starts_) {
                            if (midx == selected || midx < 0 || midx >= static_cast<int>(entities.size())) continue;
                            auto& me = entities[static_cast<usize>(midx)];
                            if (!me.locked) {
                                me.position = mstart + move_vec;
                                sync_group_transform(me);
                            }
                        }
                    } else if (gizmo_mode == GizmoMode::Rotate) {
                        // Rotation about the WORLD axis of the grabbed ring, composed on the frozen start orientation
                        // (adding to one Euler component rotated about a gimbal axis, not the ring's axis).
                        const f32 along = (mx - gizmo_start_mouse_.x) * gizmo_rot_tangent_.x +
                                          (my - gizmo_start_mouse_.y) * gizmo_rot_tangent_.y;
                        f32 deg = math::degrees(along / std::max(gizmo_rot_px_per_rad_, 1.0f)) * (shift ? 0.25f : 1.0f);
                        deg = snap_rotation_deg(deg, ctrl); // Ctrl forces angle snap even when it is off
                        gizmo_live_value_ = deg;
                        rotate_entity_world(ent, gizmo_start_rot_, gizmo_start_quat_, gizmo_start_was_quat_, a, deg);
                    } else if (gizmo_mode == GizmoMode::Scale) {
                        apply_scale_transform(a, lk, plane_lock, drag_px);
                    }
                    sync_group_transform(ent);
                    world.invalidate_contact_ao();
                }

                // Render the 3D Gizmo visuals!
                auto is_axis_hi = [&](int ax) -> bool {
                    if (hovered_axis == ax || active_gizmo_axis_ == ax) return true;
                    if (modal_transform_active_) {
                        if (modal_transform_axis_mask_ == 0) return (gizmo_mode == GizmoMode::Scale);
                        return (modal_transform_axis_mask_ & (1u << ax)) != 0;
                    }
                    return false;
                };
                if (gizmo_mode == GizmoMode::Rotate) {
                    const f32 ring_r = 68.0f * sc;
                    for (int a = 0; a < 3; ++a) {
                        const bool hi = is_axis_hi(a);
                        const Vec4 c = hi ? Vec4{1.0f, 0.94f, 0.36f, 1.0f} : cols[a];
                        const Vec3 u_ax = (a == 0) ? Vec3{0, 1, 0} : (a == 1 ? Vec3{1, 0, 0} : Vec3{1, 0, 0});
                        const Vec3 v_ax = (a == 0) ? Vec3{0, 0, 1} : (a == 1 ? Vec3{0, 0, 1} : Vec3{0, 1, 0});
                        constexpr int kRingSegs = 32;
                        Vec2 prev{};
                        bool prev_ok = false;
                        for (int s = 0; s <= kRingSegs; ++s) {
                            const f32 ang = (static_cast<f32>(s) / kRingSegs) * 2.0f * math::kPi;
                            const Vec3 wp = center + (u_ax * std::cos(ang) + v_ax * std::sin(ang)) * (gizmo_len * 0.82f);
                            Vec2 pt{};
                            const bool ok = project_3d(wp, pt);
                            if (ok && prev_ok) {
                                ui.line(prev.x, prev.y, pt.x, pt.y, (hi ? 4.5f : 2.8f) * sc, c);
                            }
                            prev = pt;
                            prev_ok = ok;
                        }
                        (void)ring_r;
                    }
                }
                for (int a = 0; a < 3; ++a) {
                    if (!tip_vis[a] || gizmo_mode == GizmoMode::Rotate) continue;
                    const bool hi = is_axis_hi(a);
                    const Vec4 c = hi ? Vec4{1.0f, 0.95f, 0.40f, 1.0f} : cols[a];
                    ui.line(origin_px.x, origin_px.y, tips[a].x, tips[a].y, (hi ? 5.0f : 3.5f) * sc, c);
                    const Vec2 d{tips[a].x - origin_px.x, tips[a].y - origin_px.y};
                    const f32 dl = std::max(1.0f, std::hypot(d.x, d.y));
                    const Vec2 dir{d.x / dl, d.y / dl};
                    const Vec2 perp{-dir.y, dir.x};
                    if (gizmo_mode == GizmoMode::Move) {
                        const Vec2 tip_end{tips[a].x + dir.x * (16.0f * sc), tips[a].y + dir.y * (16.0f * sc)};
                        const Vec2 b1{tips[a].x + perp.x * (7.5f * sc), tips[a].y + perp.y * (7.5f * sc)};
                        const Vec2 b2{tips[a].x - perp.x * (7.5f * sc), tips[a].y - perp.y * (7.5f * sc)};
                        ui.triangle(tip_end.x, tip_end.y, b1.x, b1.y, b2.x, b2.y, c);
                    } else if (gizmo_mode == GizmoMode::Scale) {
                        const f32 bs = 11.0f * sc;
                        ui.rect_rounded(tips[a].x - bs * 0.5f, tips[a].y - bs * 0.5f, bs, bs, 2.5f * sc, c);
                    } else {
                        ui.circle_filled(tips[a].x, tips[a].y, 6.5f * sc, c);
                    }
                    ui.text(tips[a].x + dir.x * 20.0f * sc - 5 * sc, tips[a].y + dir.y * 20.0f * sc - 8 * sc,
                            axis_lbl[a], 15.0f * sc, c);
                }
                const bool hi_ctr = (gizmo_mode == GizmoMode::Scale &&
                                     (hovered_axis == 3 || active_gizmo_axis_ == 3 ||
                                      (modal_transform_active_ && modal_transform_axis_mask_ == 0)));
                ui.circle_filled(origin_px.x, origin_px.y, (hi_ctr ? 9.0f : 7.0f) * sc,
                                 hi_ctr ? Vec4{1.0f, 0.95f, 0.40f, 1.0f} : Vec4{0.98f, 0.98f, 1.0f, 0.95f});
                ui.circle_outline(origin_px.x, origin_px.y, (hi_ctr ? 11.5f : 9.5f) * sc, 2.0f * sc, {0.10f, 0.14f, 0.22f, 0.9f});

                // Live drag / dynamic modal readout next to the cursor: mode, axis, value and snap in effect!
                if ((active_gizmo_axis_ >= 0 && active_gizmo_axis_ <= 3 && lmb_down) || modal_transform_active_) {
                    const renderer::UiTheme& gth = renderer::kNovaStudioTheme;
                    const u8 lk_r = modal_transform_active_ ? modal_transform_axis_mask_ : axis_lock_mask_;
                    const int lk_rn = (lk_r & 1) + ((lk_r >> 1) & 1) + ((lk_r >> 2) & 1);
                    const int disp_ax = (lk_rn == 1) ? ((lk_r & 1) ? 0 : ((lk_r & 2) ? 1 : 2))
                                      : (modal_transform_active_ ? 3 : active_gizmo_axis_);
                    const char* an = (lk_r != 0) ? axis_mask_label(lk_r)
                                   : ((disp_ax == 3) ? "XYZ" : axis_lbl[disp_ax]);
                    const Vec4 pill_col = (disp_ax >= 0 && disp_ax < 3) ? cols[disp_ax] : Vec4{1.0f, 0.95f, 0.40f, 1.0f};
                    const char* mpre = modal_transform_active_
                        ? (gizmo_mode == GizmoMode::Move ? "MOVE " : (gizmo_mode == GizmoMode::Rotate ? "ROT " : "SCALE "))
                        : "";
                    std::string rd;
                    if (gizmo_mode == GizmoMode::Move) {
                        rd = std::format("{}{}  {:+.2f} m", mpre, an, gizmo_live_value_);
                        if (snap_enabled) rd += std::format("   grid {:g} m", snap_step);
                    } else if (gizmo_mode == GizmoMode::Rotate) {
                        rd = std::format("{}{}  {:+.1f} deg", mpre, an, gizmo_live_value_);
                        if (rot_snap_enabled || ctrl) rd += std::format("   snap {:g} deg", rot_snap_deg);
                    } else if (ent.kind == EntityKind::PointLight) {
                        const char* lunit = (ent.light->type == renderer::LightType::Rect)
                            ? (disp_ax == 0 ? "Width" : (disp_ax == 1 ? "Height" : "Size"))
                            : "Radius";
                        rd = std::format("{}{}  {:.2f} m", mpre, lunit, gizmo_live_value_);
                    } else {
                        rd = std::format("{}{}  {:.3f}x", mpre, an, gizmo_live_value_);
                        if (scale_snap_enabled) rd += std::format("   step {:g}", scale_snap_step);
                    }
                    if (modal_transform_active_) {
                        rd += "   [LMB: OK | RMB/Esc: Cancel]";
                    }
                    const f32 rfs = gth.font_label * sc;
                    const f32 rw_ = ui.measure_text(rd, rfs) + 16.0f * sc;
                    const f32 rh_ = 22.0f * sc;
                    const f32 rx_ = std::min(mx + 18.0f * sc, m_x + m_w - rw_ - 4.0f * sc);
                    const f32 ry_ = std::min(my + 16.0f * sc, m_y + m_h - rh_ - 4.0f * sc);
                    ui.rect_rounded(rx_, ry_, rw_, rh_, gth.radius_md * sc, renderer::ui_alpha(gth.panel, 0.92f),
                                    pill_col, 1.2f * sc);
                    ui.text(rx_ + 8.0f * sc, ry_ + (rh_ - rfs) * 0.5f, rd, rfs, gth.text);
                }
            }
            if (viewport_layout != ViewportLayout::Single) {
                ui.pop_clip();
            }
        }

