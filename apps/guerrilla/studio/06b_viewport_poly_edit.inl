        // ---- 0. 3D MESH EDIT MODE OVERLAY, LOOP CUT PREVIEW, VERT/EDGE/FACE PICKING & SUB-ELEMENT GIZMO ----
        if (mesh_edit.active && selected >= 0 && selected < static_cast<int>(entities.size()) &&
            entities[static_cast<usize>(selected)].poly_mesh.has_value()) {
            if (viewport_layout != ViewportLayout::Single) {
                ui.push_clip(m_x, m_y, m_w, m_h);
            }
            CraftEntity& ent = entities[static_cast<usize>(selected)];
            auto& pm = *ent.poly_mesh;
            const Mat4 M = ent.model_matrix();
            const Vec3 inv_sc{
                (std::abs(ent.scale.x) > 1e-4f) ? (1.0f / ent.scale.x) : 1.0f,
                (std::abs(ent.scale.y) > 1e-4f) ? (1.0f / ent.scale.y) : 1.0f,
                (std::abs(ent.scale.z) > 1e-4f) ? (1.0f / ent.scale.z) : 1.0f,
            };
            (void)inv_sc;
            const Mat4 invM = math::inverse_affine(M); // exact inverse of the drawn transform (Euler or quaternion)

            // Project all vertices once
            std::vector<Vec2> v_px(pm.vertices.size());
            std::vector<bool> v_vis(pm.vertices.size(), false);
            for (usize i = 0; i < pm.vertices.size(); ++i) {
                v_vis[i] = project_3d(math::transform_point(M, pm.vertices[i]), v_px[i]);
            }

            // 0a. Draw base quad wireframe edges (clean non-intrusive cyan-slate).
            // Edges are cached per topology; dense meshes skip sub-pixel edges and cap the line count.
            {
                u64 fp = static_cast<u64>(pm.faces.size()) * 0x9E3779B97F4A7C15ull ^ static_cast<u64>(pm.vertices.size());
                u64 corners = 0;
                for (const auto& f : pm.faces) corners += f.verts.size();
                fp ^= corners * 0xC2B2AE3D27D4EB4Full;
                if (!pm.faces.empty()) fp ^= static_cast<u64>(pm.faces.back().verts.empty() ? 0u : pm.faces.back().verts[0]) << 17;
                if (fp != edit_edges_fp_ || edit_edges_owner_ != ent.guid) {
                    edit_edges_cache_ = pm.unique_edges();
                    edit_edges_fp_ = fp;
                    edit_edges_owner_ = ent.guid;
                }
            }
            const std::vector<renderer::PolyEdge>& all_edges = edit_edges_cache_;
            const Vec4 wire_base{0.18f, 0.72f, 0.88f, 0.45f};
            const bool dense_wire = all_edges.size() > 60000u;
            const f32 min_edge_px2 = dense_wire ? (2.0f * sc) * (2.0f * sc) : 0.0f;
            u32 wire_drawn = 0;
            for (const auto& e : all_edges) {
                if (e.a >= v_vis.size() || e.b >= v_vis.size() || !v_vis[e.a] || !v_vis[e.b]) continue;
                const f32 ex = v_px[e.b].x - v_px[e.a].x, ey = v_px[e.b].y - v_px[e.a].y;
                if (ex * ex + ey * ey < min_edge_px2) continue;
                ui.line(v_px[e.a].x, v_px[e.a].y, v_px[e.b].x, v_px[e.b].y, (dense_wire ? 1.0f : 1.35f) * sc, wire_base);
                if (++wire_drawn >= 200000u) break;
            }

            // 0b. Highlight selected Faces (soft translucent cyan tint + bright edge border)
            if (mesh_edit.select_mode == MeshSelectMode::Face) {
                for (u32 fi : mesh_edit.sel_faces) {
                    if (fi >= pm.faces.size()) continue;
                    const auto& fv = pm.faces[fi].verts;
                    if (fv.size() < 3) continue;
                    if (v_vis[fv[0]]) {
                        for (usize i = 1; i + 1 < fv.size(); ++i) {
                            if (v_vis[fv[i]] && v_vis[fv[i + 1]]) {
                                ui.triangle(v_px[fv[0]].x, v_px[fv[0]].y,
                                            v_px[fv[i]].x, v_px[fv[i]].y,
                                            v_px[fv[i + 1]].x, v_px[fv[i + 1]].y,
                                            {0.20f, 0.86f, 1.00f, 0.24f});
                            }
                        }
                    }
                    for (usize i = 0; i < fv.size(); ++i) {
                        const u32 a = fv[i], b = fv[(i + 1) % fv.size()];
                        if (v_vis[a] && v_vis[b]) {
                            ui.line(v_px[a].x, v_px[a].y, v_px[b].x, v_px[b].y, 2.8f * sc, {0.26f, 0.94f, 1.00f, 0.96f});
                        }
                    }
                }
            }

            // 0c. Highlight selected Edges
            if (mesh_edit.select_mode == MeshSelectMode::Edge) {
                for (const auto& e : mesh_edit.sel_edges) {
                    if (e.a < v_vis.size() && e.b < v_vis.size() && v_vis[e.a] && v_vis[e.b]) {
                        ui.line(v_px[e.a].x, v_px[e.a].y, v_px[e.b].x, v_px[e.b].y, 3.6f * sc, {1.00f, 0.84f, 0.26f, 0.98f});
                    }
                }
            }

            // 0d. Draw Vertices in Vertex mode
            if (mesh_edit.select_mode == MeshSelectMode::Vertex) {
                // Dense meshes: small dots, capped count (selected vertices are always drawn below)
                const bool dense_v = pm.vertices.size() > 40000u;
                u32 dots = 0;
                for (u32 vi = 0; vi < static_cast<u32>(pm.vertices.size()) && dots < 120000u; ++vi) {
                    if (!v_vis[vi]) continue;
                    ui.circle_filled(v_px[vi].x, v_px[vi].y, (dense_v ? 1.6f : 3.2f) * sc, Vec4{0.24f, 0.86f, 1.00f, 0.85f},
                                     dense_v ? 4 : 10);
                    ++dots;
                }
                for (u32 vi : mesh_edit.sel_verts) {
                    if (vi >= v_vis.size() || !v_vis[vi]) continue;
                    ui.circle_filled(v_px[vi].x, v_px[vi].y, 5.2f * sc, Vec4{1.00f, 0.84f, 0.26f, 1.0f}, 10);
                }
            }

            // Helper: point-to-2D-segment distance + parameter t
            auto seg_dist_t = [](f32 px, f32 py, Vec2 a, Vec2 b, f32& out_t) -> f32 {
                const Vec2 ab{b.x - a.x, b.y - a.y};
                const f32 ab2 = ab.x * ab.x + ab.y * ab.y;
                const f32 t = ab2 > 1e-3f ? std::clamp(((px - a.x) * ab.x + (py - a.y) * ab.y) / ab2, 0.0f, 1.0f) : 0.5f;
                out_t = t;
                return std::hypot(px - (a.x + ab.x * t), py - (a.y + ab.y * t));
            };

            // 0d2. START MODAL TOOLS (Blender-style live mouse drag: E, Alt+E, G, R, S, I, Ctrl+B, Shift+D!)
            auto start_extrude_modal = [&](int mode_kind) {
                if (mesh_edit.sel_faces.empty()) {
                    toast("Select 1+ Face first (Mode 3) to Extrude");
                    return;
                }
                mesh_edit.modal_cancel_snapshot = pm;
                push_mesh_undo(pm);
                Vec3 avg_n{0.0f, 0.0f, 0.0f};
                for (u32 fi : mesh_edit.sel_faces) {
                    if (fi < pm.faces.size()) avg_n += pm.face_normal(fi);
                }
                const f32 nlen = math::length(avg_n);
                avg_n = (nlen > 1e-5f) ? (avg_n * (1.0f / nlen)) : Vec3{0.0f, 1.0f, 0.0f};

                renderer::PolyEditResult res{};
                mesh_edit.modal_vert_normals.clear();
                mesh_edit.modal_per_vert_normal = (mode_kind != 0);
                if (mode_kind == 1) {
                    res = pm.extrude_along_normals(mesh_edit.sel_faces, 0.0f, &mesh_edit.modal_vert_normals);
                } else if (mode_kind == 2) {
                    res = pm.extrude_individual_faces(mesh_edit.sel_faces, 0.0f, &mesh_edit.modal_vert_normals);
                } else {
                    res = pm.extrude_faces(mesh_edit.sel_faces, 0.0f);
                }
                if (res.ok) {
                    mesh_edit.select_mode = MeshSelectMode::Face;
                    mesh_edit.sel_faces = std::move(res.new_faces);
                    mesh_edit.modal_verts = (mode_kind != 0) ? std::move(res.new_verts) : mesh_selected_vertex_indices(pm);
                    mesh_edit.modal_base_verts = pm.vertices;
                    Vec3 piv{0.0f, 0.0f, 0.0f};
                    for (u32 vi : mesh_edit.modal_verts) piv += pm.vertices[vi];
                    if (!mesh_edit.modal_verts.empty()) piv = piv * (1.0f / static_cast<f32>(mesh_edit.modal_verts.size()));
                    mesh_edit.modal_pivot_local = piv;
                    mesh_edit.modal_axis_local = avg_n;
                    mesh_edit.modal_start_mouse = {mx, my};
                    mesh_edit.modal_value = 0.0f;

                    Vec2 p0{}, p1{};
                    const Vec3 pw0 = math::transform_point(M, piv);
                    const Vec3 pw1 = math::transform_point(M, piv + avg_n);
                    if (project_3d(pw0, p0) && project_3d(pw1, p1)) {
                        const f32 dpx = std::hypot(p1.x - p0.x, p1.y - p0.y);
                        if (dpx > 4.0f) {
                            mesh_edit.modal_screen_dir = {(p1.x - p0.x) / dpx, (p1.y - p0.y) / dpx};
                            mesh_edit.modal_px_per_unit = std::clamp(dpx, 32.0f * sc, 420.0f * sc);
                        } else {
                            mesh_edit.modal_screen_dir = {0.0f, -1.0f};
                            mesh_edit.modal_px_per_unit = 110.0f * sc;
                        }
                        mesh_edit.modal_pivot_px = p0;
                    } else {
                        mesh_edit.modal_screen_dir = {0.0f, -1.0f};
                        mesh_edit.modal_px_per_unit = 110.0f * sc;
                        mesh_edit.modal_pivot_px = {mx, my};
                    }
                    mesh_edit.op_mode = MeshOpMode::ExtrudeDrag;
                    sync_poly_mesh_to_gpu(ent, world);
                }
            };
            if (mesh_edit.req_modal_extrude)            { mesh_edit.req_modal_extrude = false;            start_extrude_modal(0); }
            if (mesh_edit.req_modal_extrude_normals)    { mesh_edit.req_modal_extrude_normals = false;    start_extrude_modal(1); }
            if (mesh_edit.req_modal_extrude_individual) { mesh_edit.req_modal_extrude_individual = false; start_extrude_modal(2); }

            if (mesh_edit.req_modal_duplicate) {
                mesh_edit.req_modal_duplicate = false;
                if (mesh_edit.sel_faces.empty()) {
                    toast("Select 1+ Face first (Mode 3) to Duplicate [Shift+D]");
                } else {
                    mesh_edit.modal_cancel_snapshot = pm;
                    push_mesh_undo(pm);
                    auto res = pm.duplicate_faces(mesh_edit.sel_faces);
                    if (res.ok) {
                        mesh_edit.select_mode = MeshSelectMode::Face;
                        mesh_edit.sel_faces = std::move(res.new_faces);
                        sync_poly_mesh_to_gpu(ent, world);
                        mesh_edit.req_modal_grab = true; // Drop straight into Blender Grab [G]!
                    }
                }
            }
            if (mesh_edit.req_modal_grab) {
                mesh_edit.req_modal_grab = false;
                const auto sel_v = mesh_selected_vertex_indices(pm);
                if (sel_v.empty()) {
                    toast("Select Vertex, Edge, or Face first then press [G] to Move");
                } else {
                    if (mesh_edit.op_mode == MeshOpMode::None) {
                        mesh_edit.modal_cancel_snapshot = pm;
                        push_mesh_undo(pm);
                    }
                    mesh_edit.modal_verts = sel_v;
                    mesh_edit.modal_base_verts = pm.vertices;
                    Vec3 piv{0.0f, 0.0f, 0.0f};
                    for (u32 vi : sel_v) piv += pm.vertices[vi];
                    piv = piv * (1.0f / static_cast<f32>(sel_v.size()));
                    mesh_edit.modal_pivot_local = piv;
                    Vec2 ppx{m_x + m_w * 0.5f, m_y + m_h * 0.5f};
                    (void)project_3d(math::transform_point(M, piv), ppx);
                    mesh_edit.modal_pivot_px = ppx;
                    mesh_edit.modal_start_mouse = {mx, my};
                    mesh_edit.modal_axis_lock = -1;
                    mesh_edit.modal_prev_lock = -2;
                    mesh_edit.modal_value = 0.0f;
                    mesh_edit.modal_aux_value = 0.0f;
                    mesh_edit.op_mode = MeshOpMode::GrabDrag;
                }
            }
            if (mesh_edit.req_modal_rotate) {
                mesh_edit.req_modal_rotate = false;
                const auto sel_v = mesh_selected_vertex_indices(pm);
                if (sel_v.size() < 2) {
                    toast("Select 1+ Face, Edge, or 2+ Vertices then press [R] to Rotate");
                } else {
                    mesh_edit.modal_cancel_snapshot = pm;
                    push_mesh_undo(pm);
                    mesh_edit.modal_verts = sel_v;
                    mesh_edit.modal_base_verts = pm.vertices;
                    Vec3 piv{0.0f, 0.0f, 0.0f};
                    for (u32 vi : sel_v) piv += pm.vertices[vi];
                    piv = piv * (1.0f / static_cast<f32>(sel_v.size()));
                    mesh_edit.modal_pivot_local = piv;
                    Vec2 ppx{m_x + m_w * 0.5f, m_y + m_h * 0.5f};
                    (void)project_3d(math::transform_point(M, piv), ppx);
                    mesh_edit.modal_pivot_px = ppx;
                    mesh_edit.modal_start_mouse = {mx, my};
                    mesh_edit.modal_start_angle = std::atan2(my - ppx.y, mx - ppx.x);
                    mesh_edit.modal_aux_value = 0.0f; // continuous unwrapped radians accumulator
                    mesh_edit.modal_axis_lock = -1;
                    mesh_edit.modal_prev_lock = -2;
                    mesh_edit.modal_value = 0.0f;
                    mesh_edit.op_mode = MeshOpMode::RotateDrag;
                }
            }
            if (mesh_edit.req_modal_scale) {
                mesh_edit.req_modal_scale = false;
                const auto sel_v = mesh_selected_vertex_indices(pm);
                if (sel_v.size() < 2) {
                    toast("Select 1+ Face, Edge, or 2+ Vertices then press [S] to Scale");
                } else {
                    mesh_edit.modal_cancel_snapshot = pm;
                    push_mesh_undo(pm);
                    mesh_edit.modal_verts = sel_v;
                    mesh_edit.modal_base_verts = pm.vertices;
                    Vec3 piv{0.0f, 0.0f, 0.0f};
                    for (u32 vi : sel_v) piv += pm.vertices[vi];
                    piv = piv * (1.0f / static_cast<f32>(sel_v.size()));
                    mesh_edit.modal_pivot_local = piv;
                    Vec2 ppx{m_x + m_w * 0.5f, m_y + m_h * 0.5f};
                    (void)project_3d(math::transform_point(M, piv), ppx);
                    mesh_edit.modal_pivot_px = ppx;
                    mesh_edit.modal_start_mouse = {mx, my};
                    mesh_edit.modal_start_radius = std::max(32.0f * sc, std::hypot(mx - ppx.x, my - ppx.y));
                    mesh_edit.modal_axis_lock = -1;
                    mesh_edit.modal_prev_lock = -2;
                    mesh_edit.modal_value = 1.0f;
                    mesh_edit.op_mode = MeshOpMode::ScaleDrag;
                }
            }
            if (mesh_edit.req_modal_inset) {
                mesh_edit.req_modal_inset = false;
                if (mesh_edit.sel_faces.empty()) {
                    toast("Select 1+ Face first (Mode 3) then press [I] to Inset");
                } else {
                    mesh_edit.modal_cancel_snapshot = pm;
                    push_mesh_undo(pm);
                    mesh_edit.modal_inset_faces = mesh_edit.sel_faces;
                    Vec3 piv{0.0f, 0.0f, 0.0f};
                    for (u32 fi : mesh_edit.sel_faces) piv += pm.face_center(fi);
                    piv = piv * (1.0f / static_cast<f32>(mesh_edit.sel_faces.size()));
                    Vec2 ppx{m_x + m_w * 0.5f, m_y + m_h * 0.5f};
                    (void)project_3d(math::transform_point(M, piv), ppx);
                    mesh_edit.modal_pivot_px = ppx;
                    mesh_edit.modal_start_mouse = {mx, my};
                    mesh_edit.modal_start_radius = std::max(40.0f * sc, std::hypot(mx - ppx.x, my - ppx.y));
                    mesh_edit.modal_value = -1.0f; // force initial preview
                    mesh_edit.modal_aux_value = 0.0f; // live inset depth via Scroll
                    mesh_edit.op_mode = MeshOpMode::InsetDrag;
                }
            }
            if (mesh_edit.req_modal_bevel) {
                mesh_edit.req_modal_bevel = false;
                const auto bev_e = mesh_selected_edges_or_face_edges(pm);
                if (bev_e.empty()) {
                    toast("Select Edge(s) or Face(s) first then press [Ctrl+B] to Bevel");
                } else {
                    mesh_edit.modal_cancel_snapshot = pm;
                    push_mesh_undo(pm);
                    mesh_edit.modal_bevel_edges = bev_e;
                    mesh_edit.modal_start_mouse = {mx, my};
                    mesh_edit.modal_value = -1.0f; // force initial preview
                    mesh_edit.modal_prev_segs = 0;
                    mesh_edit.op_mode = MeshOpMode::BevelDrag;
                }
            }

            // 0e. LIVE BLENDER-STYLE MODAL ENGINE (Extrude, Scale, Grab, Rotate, Inset, Bevel, Alt+E Menu, Loop Cut)!
            if (mesh_edit.op_mode == MeshOpMode::ExtrudeMenu) {
                // Floating Alt+E Popup Menu right at cursor (just like Blender!)
                const Vec4 cyan_ac{0.20f, 0.84f, 0.96f, 1.0f};
                const f32 mw = 220.0f * sc;
                const f32 mh = 114.0f * sc;
                const f32 px = std::clamp(mesh_edit.extrude_menu_pos.x, m_x + 8.0f * sc, m_x + m_w - mw - 8.0f * sc);
                const f32 py = std::clamp(mesh_edit.extrude_menu_pos.y, m_y + 8.0f * sc, m_y + m_h - mh - 8.0f * sc);
                const bool over_menu = (mx >= px && mx <= px + mw && my >= py && my <= py + mh);
                ui.rect_shadow(px, py + 3.0f * sc, mw, mh, 8.0f * sc, 16.0f * sc, {0.0f, 0.0f, 0.0f, 0.55f});
                ui.rect_rounded(px, py, mw, mh, 8.0f * sc, {0.09f, 0.11f, 0.15f, 0.96f}, cyan_ac, 1.3f * sc);
                ui.text(px + 10.0f * sc, py + 6.0f * sc, "EXTRUDE  [Alt+E]", 11.0f * sc, cyan_ac);
                const char* items_ae[3] = {
                    "1  Extrude Faces (Region)",
                    "2  Extrude Along Normals",
                    "3  Extrude Individual Faces",
                };
                for (int k = 0; k < 3; ++k) {
                    const f32 ix_m = px + 6.0f * sc;
                    const f32 iy_m = py + 26.0f * sc + static_cast<f32>(k) * 27.0f * sc;
                    const f32 iw_m = mw - 12.0f * sc;
                    const f32 ih_m = 24.0f * sc;
                    const bool hov = (mx >= ix_m && mx <= ix_m + iw_m && my >= iy_m && my <= iy_m + ih_m);
                    ui.rect_rounded(ix_m, iy_m, iw_m, ih_m, 5.0f * sc,
                                    hov ? renderer::ui_alpha(renderer::kNovaStudioTheme.card_hover, 0.96f) : renderer::ui_alpha(renderer::kNovaStudioTheme.card, 0.92f),
                                    hov ? cyan_ac : Vec4{0.22f, 0.26f, 0.34f, 0.8f}, 1.0f * sc);
                    ui.text(ix_m + 8.0f * sc, iy_m + 5.0f * sc, items_ae[k], 11.0f * sc, {0.93f, 0.96f, 1.0f, 1.0f});
                    if (hov && lmb_press) {
                        mesh_edit.op_mode = MeshOpMode::None;
                        if (k == 0) mesh_edit.req_modal_extrude = true;
                        else if (k == 1) mesh_edit.req_modal_extrude_normals = true;
                        else mesh_edit.req_modal_extrude_individual = true;
                    }
                }
                if ((lmb_press && !over_menu) || input.was_pressed(platform::MouseButton::Right)) {
                    mesh_edit.op_mode = MeshOpMode::None;
                }
            } else if (mesh_edit.op_mode == MeshOpMode::ExtrudeDrag) {
                if (input.was_pressed(platform::MouseButton::Right)) {
                    cancel_mesh_modal(world);
                } else {
                    const f32 proj_px = (mx - mesh_edit.modal_start_mouse.x) * mesh_edit.modal_screen_dir.x +
                                        (my - mesh_edit.modal_start_mouse.y) * mesh_edit.modal_screen_dir.y;
                    const f32 sens = shift ? 0.25f : 1.0f;
                    f32 dist = (proj_px / std::max(16.0f, mesh_edit.modal_px_per_unit)) * sens;
                    if (snap_enabled) dist = std::round(dist * 4.0f) * 0.25f;
                    if (std::abs(dist - mesh_edit.modal_value) > 1e-4f &&
                        mesh_edit.modal_base_verts.size() == pm.vertices.size()) {
                        mesh_edit.modal_value = dist;
                        mesh_edit.extrude_dist = dist;
                        if (mesh_edit.modal_per_vert_normal &&
                            mesh_edit.modal_vert_normals.size() == mesh_edit.modal_verts.size()) {
                            for (usize k = 0; k < mesh_edit.modal_verts.size(); ++k) {
                                const u32 vi = mesh_edit.modal_verts[k];
                                pm.vertices[vi] = mesh_edit.modal_base_verts[vi] + mesh_edit.modal_vert_normals[k] * dist;
                            }
                        } else {
                            for (u32 vi : mesh_edit.modal_verts) {
                                pm.vertices[vi] = mesh_edit.modal_base_verts[vi] + mesh_edit.modal_axis_local * dist;
                            }
                        }
                        sync_poly_mesh_to_gpu(ent, world);
                    }
                    ui.line(mesh_edit.modal_pivot_px.x, mesh_edit.modal_pivot_px.y, mx, my, 1.5f * sc, {0.26f, 0.94f, 1.0f, 0.75f});
                    const std::string hud = std::format("EXTRUDE: {:+.2f}m   [LMB Confirm | RMB/ESC Cancel]", mesh_edit.modal_value);
                    const f32 hw = ui.measure_text(hud, 11.5f * sc) + 16.0f * sc;
                    ui.rect_rounded(mx + 14.0f * sc, my - 26.0f * sc, hw, 24.0f * sc, 5.0f * sc, {0.08f, 0.11f, 0.16f, 0.92f}, {0.26f, 0.94f, 1.0f, 0.9f}, 1.2f * sc);
                    ui.text(mx + 22.0f * sc, my - 21.0f * sc, hud, 11.5f * sc, {0.92f, 0.98f, 1.0f, 1.0f});
                    if (lmb_press && !pointer_over_ui_) {
                        mesh_edit.op_mode = MeshOpMode::None;
                        toast(std::format("Extruded {:+.2f}m", mesh_edit.modal_value));
                    }
                }
            } else if (mesh_edit.op_mode == MeshOpMode::GrabDrag) {
                if (input.was_pressed(platform::MouseButton::Right)) {
                    cancel_mesh_modal(world);
                } else {
                    const Vec3 pw = math::transform_point(M, mesh_edit.modal_pivot_local);
                    const f32 cam_dist = std::max(1.0f, math::length(cam.position - pw));
                    const f32 world_per_px = (2.0f * cam_dist * std::tan(cam.fov_y * 0.5f)) / std::max(1.0f, m_h);
                    const f32 sens = shift ? 0.25f : 1.0f;
                    const f32 dx_px = (mx - mesh_edit.modal_start_mouse.x) * sens;
                    const f32 dy_px = (my - mesh_edit.modal_start_mouse.y) * sens;
                    const Vec3 fwd_c = math::normalize(cam.target - cam.position);
                    const Vec3 right_c = math::normalize(math::cross(fwd_c, cam.up));
                    const Vec3 up_c = math::cross(right_c, fwd_c);
                    Vec3 world_delta = right_c * (dx_px * world_per_px) - up_c * (dy_px * world_per_px);
                    if (mesh_edit.modal_axis_lock == 0) world_delta = {world_delta.x, 0.0f, 0.0f};
                    else if (mesh_edit.modal_axis_lock == 1) world_delta = {0.0f, world_delta.y, 0.0f};
                    else if (mesh_edit.modal_axis_lock == 2) world_delta = {0.0f, 0.0f, world_delta.z};
                    if (snap_enabled) {
                        world_delta.x = std::round(world_delta.x * 4.0f) * 0.25f;
                        world_delta.y = std::round(world_delta.y * 4.0f) * 0.25f;
                        world_delta.z = std::round(world_delta.z * 4.0f) * 0.25f;
                    }
                    const f32 dmag = math::length(world_delta);
                    if ((std::abs(dx_px - mesh_edit.modal_value) > 0.25f ||
                         std::abs(dy_px - mesh_edit.modal_aux_value) > 0.25f ||
                         mesh_edit.modal_prev_lock != mesh_edit.modal_axis_lock) &&
                        mesh_edit.modal_base_verts.size() == pm.vertices.size()) {
                        mesh_edit.modal_value = dx_px;
                        mesh_edit.modal_aux_value = dy_px;
                        mesh_edit.modal_prev_lock = mesh_edit.modal_axis_lock;
                        const Vec3 l0 = math::transform_point(invM, pw);
                        const Vec3 l1 = math::transform_point(invM, pw + world_delta);
                        const Vec3 local_delta = l1 - l0;
                        for (u32 vi : mesh_edit.modal_verts) {
                            pm.vertices[vi] = mesh_edit.modal_base_verts[vi] + local_delta;
                        }
                        sync_poly_mesh_to_gpu(ent, world);
                    }
                    const Vec4 lock_col = (mesh_edit.modal_axis_lock == 0) ? Vec4{0.96f, 0.30f, 0.32f, 0.95f}
                                        : (mesh_edit.modal_axis_lock == 1) ? Vec4{0.26f, 0.88f, 0.44f, 0.95f}
                                        : (mesh_edit.modal_axis_lock == 2) ? Vec4{0.30f, 0.62f, 1.00f, 0.95f}
                                                                           : Vec4{0.26f, 0.94f, 1.00f, 0.92f};
                    const char* ax_name = (mesh_edit.modal_axis_lock == 0) ? "X"
                                        : (mesh_edit.modal_axis_lock == 1) ? "Y"
                                        : (mesh_edit.modal_axis_lock == 2) ? "Z" : "FREE";
                    ui.line(mesh_edit.modal_pivot_px.x, mesh_edit.modal_pivot_px.y, mx, my, 1.5f * sc, lock_col);
                    const std::string hud = std::format("MOVE [{}]: {:.2f}m   [X/Y/Z Axis | LMB Confirm | RMB Cancel]", ax_name, dmag);
                    const f32 hw = ui.measure_text(hud, 11.5f * sc) + 16.0f * sc;
                    ui.rect_rounded(mx + 14.0f * sc, my - 26.0f * sc, hw, 24.0f * sc, 5.0f * sc, {0.08f, 0.11f, 0.16f, 0.92f}, lock_col, 1.2f * sc);
                    ui.text(mx + 22.0f * sc, my - 21.0f * sc, hud, 11.5f * sc, {0.96f, 0.98f, 1.0f, 1.0f});
                    if (lmb_press && !pointer_over_ui_) {
                        mesh_edit.op_mode = MeshOpMode::None;
                        toast(std::format("Moved [{}] {:.2f}m", ax_name, dmag));
                    }
                }
            } else if (mesh_edit.op_mode == MeshOpMode::RotateDrag) {
                if (input.was_pressed(platform::MouseButton::Right)) {
                    cancel_mesh_modal(world);
                } else {
                    const f32 dx_p = mx - mesh_edit.modal_pivot_px.x;
                    const f32 dy_p = my - mesh_edit.modal_pivot_px.y;
                    if (dx_p * dx_p + dy_p * dy_p > 16.0f) {
                        const f32 cur_ang = std::atan2(dy_p, dx_p);
                        f32 step_rad = cur_ang - mesh_edit.modal_start_angle;
                        // Unwrap smoothly across the -pi / +pi boundary so there is NEVER a 360 deg jump!
                        while (step_rad >  math::kPi) step_rad -= 2.0f * math::kPi;
                        while (step_rad < -math::kPi) step_rad += 2.0f * math::kPi;
                        mesh_edit.modal_start_angle = cur_ang;
                        mesh_edit.modal_aux_value += step_rad * (shift ? 0.25f : 1.0f);
                    }
                    f32 deg = math::degrees(mesh_edit.modal_aux_value);
                    deg = snap_rotation_deg(deg, ctrl);
                    if ((std::abs(deg - mesh_edit.modal_value) > 0.05f ||
                         mesh_edit.modal_prev_lock != mesh_edit.modal_axis_lock) &&
                        mesh_edit.modal_base_verts.size() == pm.vertices.size()) {
                        mesh_edit.modal_value = deg;
                        mesh_edit.modal_prev_lock = mesh_edit.modal_axis_lock;
                        const Vec3 pw = math::transform_point(M, mesh_edit.modal_pivot_local);
                        const Vec3 to_cam = math::normalize(cam.position - pw);
                        Vec3 world_axis = (mesh_edit.modal_axis_lock == 0) ? Vec3{1, 0, 0}
                                        : (mesh_edit.modal_axis_lock == 1) ? Vec3{0, 1, 0}
                                        : (mesh_edit.modal_axis_lock == 2) ? Vec3{0, 0, 1}
                                                                           : to_cam;
                        // Convert world axis into entity local space and align sign so clockwise mouse = clockwise 3D rotation!
                        const Vec3 la0 = math::transform_point(invM, pw);
                        const Vec3 la1 = math::transform_point(invM, pw + world_axis);
                        const f32 lalen = math::length(la1 - la0);
                        const Vec3 local_axis = (lalen > 1e-5f) ? ((la1 - la0) * (1.0f / lalen)) : Vec3{0, 1, 0};
                        const f32 facing_sign = (math::dot(world_axis, to_cam) >= 0.0f) ? -1.0f : 1.0f;
                        const Mat4 R = math::rotate(local_axis, math::radians(deg * facing_sign));
                        for (u32 vi : mesh_edit.modal_verts) {
                            const Vec3 rel = mesh_edit.modal_base_verts[vi] - mesh_edit.modal_pivot_local;
                            pm.vertices[vi] = mesh_edit.modal_pivot_local + math::transform_point(R, rel);
                        }
                        sync_poly_mesh_to_gpu(ent, world);
                    }
                    const Vec4 lock_col = (mesh_edit.modal_axis_lock == 0) ? Vec4{0.96f, 0.30f, 0.32f, 0.95f}
                                        : (mesh_edit.modal_axis_lock == 1) ? Vec4{0.26f, 0.88f, 0.44f, 0.95f}
                                        : (mesh_edit.modal_axis_lock == 2) ? Vec4{0.30f, 0.62f, 1.00f, 0.95f}
                                                                           : Vec4{0.82f, 0.56f, 1.00f, 0.95f};
                    const char* ax_name = (mesh_edit.modal_axis_lock == 0) ? "X"
                                        : (mesh_edit.modal_axis_lock == 1) ? "Y"
                                        : (mesh_edit.modal_axis_lock == 2) ? "Z" : "VIEW";
                    ui.line(mesh_edit.modal_pivot_px.x, mesh_edit.modal_pivot_px.y, mx, my, 1.6f * sc, lock_col);
                    ui.circle_outline(mesh_edit.modal_pivot_px.x, mesh_edit.modal_pivot_px.y, 10.0f * sc, 1.6f * sc, lock_col);
                    const std::string hud = std::format("ROTATE [{}]: {:+.1f} deg   [X/Y/Z Axis | LMB Confirm | RMB Cancel]", ax_name, mesh_edit.modal_value);
                    const f32 hw = ui.measure_text(hud, 11.5f * sc) + 16.0f * sc;
                    ui.rect_rounded(mx + 14.0f * sc, my - 26.0f * sc, hw, 24.0f * sc, 5.0f * sc, {0.08f, 0.11f, 0.16f, 0.92f}, lock_col, 1.2f * sc);
                    ui.text(mx + 22.0f * sc, my - 21.0f * sc, hud, 11.5f * sc, {0.96f, 0.98f, 1.0f, 1.0f});
                    if (lmb_press && !pointer_over_ui_) {
                        mesh_edit.op_mode = MeshOpMode::None;
                        toast(std::format("Rotated [{}] {:+.1f} deg", ax_name, mesh_edit.modal_value));
                    }
                }
            } else if (mesh_edit.op_mode == MeshOpMode::InsetDrag) {
                if (input.was_pressed(platform::MouseButton::Right)) {
                    cancel_mesh_modal(world);
                } else {
                    const f32 wh = input.wheel_delta();
                    if (std::abs(wh) > 0.05f) {
                        mesh_edit.modal_aux_value = std::clamp(mesh_edit.modal_aux_value + wh * 0.06f, -1.5f, 1.5f);
                    }
                    const f32 cur_r = std::hypot(mx - mesh_edit.modal_pivot_px.x, my - mesh_edit.modal_pivot_px.y);
                    f32 raw_t = 1.0f - (cur_r / std::max(24.0f, mesh_edit.modal_start_radius));
                    if (shift) raw_t *= 0.4f;
                    const f32 thickness = std::clamp(0.18f + raw_t * 0.75f, 0.03f, 0.88f);
                    const bool dirty = (std::abs(thickness - mesh_edit.modal_value) > 0.004f) ||
                                       (std::abs(mesh_edit.modal_aux_value - mesh_edit.inset_depth) > 0.004f);
                    if (dirty) {
                        mesh_edit.modal_value = thickness;
                        mesh_edit.inset_thickness = thickness;
                        mesh_edit.inset_depth = mesh_edit.modal_aux_value;
                        pm = mesh_edit.modal_cancel_snapshot;
                        auto res = pm.inset_faces(mesh_edit.modal_inset_faces, thickness, mesh_edit.inset_depth);
                        if (res.ok) {
                            mesh_edit.sel_faces = std::move(res.new_faces);
                            sync_poly_mesh_to_gpu(ent, world);
                        }
                    }
                    ui.line(mesh_edit.modal_pivot_px.x, mesh_edit.modal_pivot_px.y, mx, my, 1.5f * sc, {0.26f, 0.94f, 1.0f, 0.8f});
                    const std::string hud = std::format("INSET: {:.0f}% | Depth: {:+.2f}m   [Scroll Depth | LMB Confirm | RMB Cancel]",
                                                        mesh_edit.inset_thickness * 100.0f, mesh_edit.inset_depth);
                    const f32 hw = ui.measure_text(hud, 11.5f * sc) + 16.0f * sc;
                    ui.rect_rounded(mx + 14.0f * sc, my - 26.0f * sc, hw, 24.0f * sc, 5.0f * sc, {0.08f, 0.11f, 0.16f, 0.92f}, {0.26f, 0.94f, 1.0f, 0.9f}, 1.2f * sc);
                    ui.text(mx + 22.0f * sc, my - 21.0f * sc, hud, 11.5f * sc, {0.92f, 0.98f, 1.0f, 1.0f});
                    if (lmb_press && !pointer_over_ui_) {
                        mesh_edit.op_mode = MeshOpMode::None;
                        toast(std::format("Inset {:.0f}% (depth {:+.2f}m)", mesh_edit.inset_thickness * 100.0f, mesh_edit.inset_depth));
                    }
                }
            } else if (mesh_edit.op_mode == MeshOpMode::BevelDrag) {
                if (input.was_pressed(platform::MouseButton::Right)) {
                    cancel_mesh_modal(world);
                } else {
                    const f32 wh = input.wheel_delta();
                    if (wh > 0.1f) mesh_edit.bevel_segments = std::min(6u, mesh_edit.bevel_segments + 1u);
                    if (wh < -0.1f) mesh_edit.bevel_segments = std::max(1u, mesh_edit.bevel_segments - 1u);
                    const f32 dpx = std::hypot(mx - mesh_edit.modal_start_mouse.x, my - mesh_edit.modal_start_mouse.y);
                    const f32 sens = shift ? 0.30f : 1.0f;
                    const f32 width = std::clamp(0.015f + (dpx / (520.0f * sc)) * sens, 0.008f, 0.45f);
                    const bool dirty = (std::abs(width - mesh_edit.modal_value) > 0.002f) ||
                                       (mesh_edit.bevel_segments != mesh_edit.modal_prev_segs);
                    if (dirty) {
                        mesh_edit.modal_value = width;
                        mesh_edit.bevel_width = width;
                        mesh_edit.modal_prev_segs = mesh_edit.bevel_segments;
                        pm = mesh_edit.modal_cancel_snapshot;
                        auto res = pm.bevel_edges(mesh_edit.modal_bevel_edges, width, mesh_edit.bevel_segments);
                        if (res.ok) {
                            mesh_edit.select_mode = MeshSelectMode::Face;
                            mesh_edit.sel_faces = std::move(res.new_faces);
                            sync_poly_mesh_to_gpu(ent, world);
                        }
                    }
                    const Vec4 bev_amber{0.96f, 0.72f, 0.24f, 0.95f};
                    ui.line(mesh_edit.modal_start_mouse.x, mesh_edit.modal_start_mouse.y, mx, my, 1.6f * sc, bev_amber);
                    const std::string hud = std::format("BEVEL: {:.3f}m | Segs: {}   [Scroll Segs | LMB Confirm | RMB Cancel]",
                                                        mesh_edit.bevel_width, mesh_edit.bevel_segments);
                    const f32 hw = ui.measure_text(hud, 11.5f * sc) + 16.0f * sc;
                    ui.rect_rounded(mx + 14.0f * sc, my - 26.0f * sc, hw, 24.0f * sc, 5.0f * sc, {0.08f, 0.11f, 0.16f, 0.92f}, bev_amber, 1.2f * sc);
                    ui.text(mx + 22.0f * sc, my - 21.0f * sc, hud, 11.5f * sc, {1.0f, 0.95f, 0.85f, 1.0f});
                    if (lmb_press && !pointer_over_ui_) {
                        mesh_edit.op_mode = MeshOpMode::None;
                        toast(std::format("Beveled {:.3f}m ({} segs)", mesh_edit.bevel_width, mesh_edit.bevel_segments));
                    }
                }
            } else if (mesh_edit.op_mode == MeshOpMode::ScaleDrag) {
                if (input.was_pressed(platform::MouseButton::Right)) {
                    cancel_mesh_modal(world);
                } else {
                    const f32 cur_r = std::hypot(mx - mesh_edit.modal_pivot_px.x, my - mesh_edit.modal_pivot_px.y);
                    f32 raw_f = cur_r / std::max(16.0f, mesh_edit.modal_start_radius);
                    if (shift) raw_f = 1.0f + (raw_f - 1.0f) * 0.25f;
                    f32 factor = std::clamp(raw_f, 0.02f, 10.0f);
                    if (scale_snap_enabled) {
                        const f32 fst = std::max(scale_snap_step, 0.01f);
                        factor = std::max(0.05f, std::round(factor / fst) * fst);
                    }
                    static int prev_scale_lock = -2;
                    const bool scale_dirty = (std::abs(factor - mesh_edit.modal_value) > 1e-4f) ||
                                             (prev_scale_lock != mesh_edit.modal_axis_lock);
                    if (scale_dirty && mesh_edit.modal_base_verts.size() == pm.vertices.size()) {
                        prev_scale_lock = mesh_edit.modal_axis_lock;
                        mesh_edit.modal_value = factor;
                        for (u32 vi : mesh_edit.modal_verts) {
                            Vec3 rel = mesh_edit.modal_base_verts[vi] - mesh_edit.modal_pivot_local;
                            if (mesh_edit.modal_axis_lock == 0) rel.x *= factor;
                            else if (mesh_edit.modal_axis_lock == 1) rel.y *= factor;
                            else if (mesh_edit.modal_axis_lock == 2) rel.z *= factor;
                            else rel = rel * factor;
                            pm.vertices[vi] = mesh_edit.modal_pivot_local + rel;
                        }
                        sync_poly_mesh_to_gpu(ent, world);
                    }
                    // Iconic Blender pivot-to-cursor scale guide line + axis-lock badge
                    const Vec4 lock_col = (mesh_edit.modal_axis_lock == 0) ? Vec4{0.96f, 0.30f, 0.32f, 0.95f}
                                        : (mesh_edit.modal_axis_lock == 1) ? Vec4{0.26f, 0.88f, 0.44f, 0.95f}
                                        : (mesh_edit.modal_axis_lock == 2) ? Vec4{0.30f, 0.62f, 1.00f, 0.95f}
                                                                           : Vec4{1.00f, 0.86f, 0.28f, 0.92f};
                    const char* ax_name = (mesh_edit.modal_axis_lock == 0) ? "X"
                                        : (mesh_edit.modal_axis_lock == 1) ? "Y"
                                        : (mesh_edit.modal_axis_lock == 2) ? "Z" : "XYZ";
                    ui.line(mesh_edit.modal_pivot_px.x, mesh_edit.modal_pivot_px.y, mx, my, 1.6f * sc, lock_col);
                    ui.circle_outline(mesh_edit.modal_pivot_px.x, mesh_edit.modal_pivot_px.y, 6.0f * sc, 1.8f * sc, lock_col);
                    const std::string hud = std::format("SCALE [{}]: {:.2f}x   [X/Y/Z Axis | LMB Confirm | RMB Cancel]", ax_name, mesh_edit.modal_value);
                    const f32 hw = ui.measure_text(hud, 11.5f * sc) + 16.0f * sc;
                    ui.rect_rounded(mx + 14.0f * sc, my - 26.0f * sc, hw, 24.0f * sc, 5.0f * sc, {0.08f, 0.11f, 0.16f, 0.92f}, lock_col, 1.2f * sc);
                    ui.text(mx + 22.0f * sc, my - 21.0f * sc, hud, 11.5f * sc, {0.96f, 0.98f, 1.0f, 1.0f});
                    if (lmb_press && !pointer_over_ui_) {
                        mesh_edit.op_mode = MeshOpMode::None;
                        toast(std::format("Scaled [{}] {:.2f}x", ax_name, mesh_edit.modal_value));
                    }
                }
            } else if (mesh_edit.op_mode == MeshOpMode::LoopCut) {
                if (!pointer_over_ui_) {
                    const f32 wh = input.wheel_delta();
                    if (wh > 0.1f) mesh_edit.loop_cut_count = std::min(8u, mesh_edit.loop_cut_count + 1u);
                    if (wh < -0.1f) mesh_edit.loop_cut_count = std::max(1u, mesh_edit.loop_cut_count - 1u);
                    if (input.was_pressed(platform::MouseButton::Right)) {
                        mesh_edit.op_mode = MeshOpMode::None;
                        toast("Loop Cut cancelled");
                    }
                }
                renderer::PolyEdge best_e{};
                f32 best_d = 38.0f * sc;
                f32 best_slide = 0.5f;
                for (const auto& e : all_edges) {
                    if (!v_vis[e.a] || !v_vis[e.b]) continue;
                    f32 t = 0.5f;
                    const f32 d = seg_dist_t(mx, my, v_px[e.a], v_px[e.b], t);
                    if (d < best_d) {
                        best_d = d;
                        best_e = e;
                        best_slide = (std::abs(t - 0.5f) < 0.06f || snap_enabled) ? (std::round(t * 4.0f) * 0.25f) : t;
                    }
                }
                if (best_e.valid()) {
                    mesh_edit.hovered_loop_edge = best_e;
                    mesh_edit.loop_cut_slide = std::clamp(best_slide, 0.08f, 0.92f);
                    const auto preview = pm.loop_cut_preview(best_e, mesh_edit.loop_cut_slide, mesh_edit.loop_cut_count);
                    for (const auto& [pa, pb] : preview) {
                        Vec2 sa{}, sb{};
                        if (project_3d(math::transform_point(M, pa), sa) && project_3d(math::transform_point(M, pb), sb)) {
                            ui.line(sa.x, sa.y, sb.x, sb.y, 4.2f * sc, {1.00f, 0.86f, 0.20f, 0.35f});
                            ui.line(sa.x, sa.y, sb.x, sb.y, 2.2f * sc, {1.00f, 0.94f, 0.45f, 0.98f});
                        }
                    }
                    if (lmb_press && !pointer_over_ui_) {
                        push_mesh_undo(pm);
                        auto res = pm.loop_cut(best_e, mesh_edit.loop_cut_slide, mesh_edit.loop_cut_count);
                        if (res.ok) {
                            mesh_edit.clear_selection();
                            mesh_edit.select_mode = MeshSelectMode::Edge;
                            mesh_edit.sel_edges = std::move(res.new_edges);
                            mesh_edit.op_mode = MeshOpMode::None;
                            sync_poly_mesh_to_gpu(ent, world);
                            toast(std::format("Loop Cut applied ({} cut{})", mesh_edit.loop_cut_count, mesh_edit.loop_cut_count > 1 ? "s" : ""));
                        }
                    }
                }
            } else {
                // 0f. SUB-ELEMENT 3D RGB GIZMO (Move / Scale / Rotate selected Vertices, Edges, or Faces!)
                if (!lmb_down) mesh_edit.active_gizmo_axis = -1;
                const std::vector<u32> sel_v = mesh_selected_vertex_indices(pm);
                if (!sel_v.empty()) {
                    Vec3 pivot_local{0.0f, 0.0f, 0.0f};
                    for (u32 vi : sel_v) pivot_local += pm.vertices[vi];
                    pivot_local = pivot_local * (1.0f / static_cast<f32>(sel_v.size()));
                    const Vec3 pivot_world = math::transform_point(M, pivot_local);

                    Vec2 origin_px{};
                    if (project_3d(pivot_world, origin_px)) {
                        const f32 cam_dist = std::max(1.0f, math::length(cam.position - pivot_world));
                        const f32 fov_k = std::tan(std::clamp(cam.fov_y, 0.05f, 2.2f) * 0.5f) / std::tan(math::radians(68.0f) * 0.5f);
                        const f32 gizmo_len = cam_dist * 0.14f * fov_k;
                        const Vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
                        const Vec4 cols[3] = {
                            {0.96f, 0.28f, 0.30f, 0.96f},
                            {0.26f, 0.88f, 0.44f, 0.96f},
                            {0.28f, 0.60f, 0.98f, 0.96f},
                        };
                        int hovered_axis = -1;
                        Vec2 tips[3]{};
                        bool tip_vis[3]{};
                        for (int a = 0; a < 3; ++a) {
                            tip_vis[a] = project_3d(pivot_world + axes[a] * gizmo_len, tips[a]);
                            if (tip_vis[a] && !pointer_over_ui_) {
                                f32 dummy_t = 0.0f;
                                if (seg_dist_t(mx, my, origin_px, tips[a], dummy_t) < 16.0f * sc) {
                                    hovered_axis = a;
                                }
                            }
                        }
                        if (lmb_press && hovered_axis >= 0 && !pointer_over_ui_) {
                            push_mesh_undo(pm);
                            mesh_edit.active_gizmo_axis = hovered_axis;
                            mesh_edit.gizmo_start_mouse = {mx, my};
                            mesh_edit.gizmo_start_verts = pm.vertices;
                            mesh_edit.gizmo_start_pivot = pivot_local;
                            mesh_edit.gizmo_start_world_center = pivot_world;
                            const Vec2 sdir{tips[hovered_axis].x - origin_px.x, tips[hovered_axis].y - origin_px.y};
                            const f32 slen = std::hypot(sdir.x, sdir.y);
                            if (slen > 4.0f) {
                                mesh_edit.gizmo_start_axis_dir = {sdir.x / slen, sdir.y / slen};
                                mesh_edit.gizmo_start_world_per_px = gizmo_len / std::max(slen, 24.0f * sc);
                            } else {
                                mesh_edit.gizmo_start_axis_dir = {1.0f, 0.0f};
                                mesh_edit.gizmo_start_world_per_px = (2.0f * cam_dist * std::tan(cam.fov_y * 0.5f)) / std::max(m_h, 1.0f);
                            }
                            Vec3 ro0, rd0;
                            screen_ray(mx, my, ro0, rd0);
                            f32 s0 = 0.0f;
                            mesh_edit.gizmo_use_ray_axis = ray_closest_axis_t(
                                ro0, rd0, pivot_world, axes[hovered_axis], mesh_edit.gizmo_start_axis_t, s0);
                        }
                        if (mesh_edit.active_gizmo_axis >= 0 && lmb_down &&
                            mesh_edit.gizmo_start_verts.size() == pm.vertices.size()) {
                            const int a = mesh_edit.active_gizmo_axis;
                            const f32 drag_px = (mx - mesh_edit.gizmo_start_mouse.x) * mesh_edit.gizmo_start_axis_dir.x +
                                                (my - mesh_edit.gizmo_start_mouse.y) * mesh_edit.gizmo_start_axis_dir.y;

                            if (gizmo_mode == GizmoMode::Scale) {
                                const f32 factor = std::clamp(1.0f + drag_px / 110.0f, 0.05f, 8.0f);
                                for (u32 vi : sel_v) {
                                    Vec3 rel = mesh_edit.gizmo_start_verts[vi] - mesh_edit.gizmo_start_pivot;
                                    if (shift) {
                                        rel = rel * factor; // Uniform scale with Shift
                                    } else {
                                        if (a == 0) rel.x *= factor;
                                        if (a == 1) rel.y *= factor;
                                        if (a == 2) rel.z *= factor;
                                    }
                                    pm.vertices[vi] = mesh_edit.gizmo_start_pivot + rel;
                                }
                            } else {
                                f32 delta = drag_px * mesh_edit.gizmo_start_world_per_px;
                                if (mesh_edit.gizmo_use_ray_axis) {
                                    Vec3 ro, rd;
                                    screen_ray(mx, my, ro, rd);
                                    f32 t_cur = 0.0f, s_cur = 0.0f;
                                    if (ray_closest_axis_t(ro, rd, mesh_edit.gizmo_start_world_center, axes[a], t_cur, s_cur)) {
                                        const f32 ray_d = t_cur - mesh_edit.gizmo_start_axis_t;
                                        if (std::abs(ray_d) <= std::max(30.0f, cam_dist * 5.0f)) {
                                            delta = ray_d;
                                        }
                                    }
                                }
                                if (shift) delta *= 0.25f;
                                if (snap_enabled) delta = std::round(delta * 4.0f) * 0.25f;
                                // Convert world-axis offset into entity local space (using frozen start world center!)
                                const Vec3 w0 = math::transform_point(invM, mesh_edit.gizmo_start_world_center);
                                const Vec3 w1 = math::transform_point(invM, mesh_edit.gizmo_start_world_center + axes[a] * delta);
                                const Vec3 local_delta = w1 - w0;
                                for (u32 vi : sel_v) {
                                    pm.vertices[vi] = mesh_edit.gizmo_start_verts[vi] + local_delta;
                                }
                            }
                            sync_poly_mesh_to_gpu(ent, world);
                        }
                        for (int a = 0; a < 3; ++a) {
                            if (!tip_vis[a]) continue;
                            const bool hi = (hovered_axis == a || mesh_edit.active_gizmo_axis == a);
                            const Vec4 c = hi ? Vec4{1.0f, 0.95f, 0.40f, 1.0f} : cols[a];
                            ui.line(origin_px.x, origin_px.y, tips[a].x, tips[a].y, (hi ? 4.5f : 3.2f) * sc, c);
                            const Vec2 d{tips[a].x - origin_px.x, tips[a].y - origin_px.y};
                            const f32 dl = std::max(1.0f, std::hypot(d.x, d.y));
                            const Vec2 dir{d.x / dl, d.y / dl};
                            const Vec2 perp{-dir.y, dir.x};
                            if (gizmo_mode == GizmoMode::Scale) {
                                const f32 bs = 9.5f * sc;
                                ui.rect_rounded(tips[a].x - bs * 0.5f, tips[a].y - bs * 0.5f, bs, bs, 2.0f * sc, c);
                            } else {
                                const Vec2 tip_end{tips[a].x + dir.x * (13.0f * sc), tips[a].y + dir.y * (13.0f * sc)};
                                const Vec2 b1{tips[a].x + perp.x * (6.0f * sc), tips[a].y + perp.y * (6.0f * sc)};
                                const Vec2 b2{tips[a].x - perp.x * (6.0f * sc), tips[a].y - perp.y * (6.0f * sc)};
                                ui.triangle(tip_end.x, tip_end.y, b1.x, b1.y, b2.x, b2.y, c);
                            }
                        }
                        ui.circle_filled(origin_px.x, origin_px.y, 5.5f * sc, {0.20f, 0.86f, 1.0f, 0.95f});
                    }
                }

                // 0g. VERTEX / EDGE (Alt+Click Loop!) / FACE PICKING
                if (lmb_press && !pointer_over_ui_ && mesh_edit.active_gizmo_axis < 0) {
                    if (mesh_edit.select_mode == MeshSelectMode::Vertex) {
                        i32 best_v = -1;
                        f32 best_d = 18.0f * sc;
                        for (u32 vi = 0; vi < static_cast<u32>(pm.vertices.size()); ++vi) {
                            if (!v_vis[vi]) continue;
                            const f32 d = std::hypot(mx - v_px[vi].x, my - v_px[vi].y);
                            if (d < best_d) { best_d = d; best_v = static_cast<i32>(vi); }
                        }
                        if (!shift) mesh_edit.sel_verts.clear();
                        if (best_v >= 0) {
                            const u32 vu = static_cast<u32>(best_v);
                            auto it = std::find(mesh_edit.sel_verts.begin(), mesh_edit.sel_verts.end(), vu);
                            if (it != mesh_edit.sel_verts.end()) mesh_edit.sel_verts.erase(it);
                            else mesh_edit.sel_verts.push_back(vu);
                        }
                    } else if (mesh_edit.select_mode == MeshSelectMode::Edge) {
                        renderer::PolyEdge best_e{};
                        f32 best_d = 16.0f * sc;
                        for (const auto& e : all_edges) {
                            if (!v_vis[e.a] || !v_vis[e.b]) continue;
                            f32 t = 0.5f;
                            const f32 d = seg_dist_t(mx, my, v_px[e.a], v_px[e.b], t);
                            if (d < best_d) { best_d = d; best_e = e; }
                        }
                        if (!shift) mesh_edit.sel_edges.clear();
                        if (best_e.valid()) {
                            if (alt) {
                                // Alt+Click selects the entire Edge Loop (just like Blender!)
                                const auto loop = pm.edge_loop(best_e);
                                for (const auto& le : loop) {
                                    if (std::find(mesh_edit.sel_edges.begin(), mesh_edit.sel_edges.end(), le) == mesh_edit.sel_edges.end()) {
                                        mesh_edit.sel_edges.push_back(le);
                                    }
                                }
                                toast(std::format("Selected Edge Loop ({} edges)", loop.size()));
                            } else {
                                auto it = std::find(mesh_edit.sel_edges.begin(), mesh_edit.sel_edges.end(), best_e);
                                if (it != mesh_edit.sel_edges.end()) mesh_edit.sel_edges.erase(it);
                                else mesh_edit.sel_edges.push_back(best_e);
                            }
                        }
                    } else {
                        // Face Mode: exact local-space raycast
                        Vec3 ro, rd;
                        screen_ray(mx, my, ro, rd);
                        const Vec3 lro = math::transform_point(invM, ro);
                        const Vec3 lrd = math::normalize(math::transform_point(invM, ro + rd) - lro);
                        f32 hit_t = 0.0f;
                        const i32 hit_f = pm.raycast_face(lro, lrd, hit_t);
                        if (!shift) mesh_edit.sel_faces.clear();
                        if (hit_f >= 0) {
                            const u32 fu = static_cast<u32>(hit_f);
                            auto it = std::find(mesh_edit.sel_faces.begin(), mesh_edit.sel_faces.end(), fu);
                            if (it != mesh_edit.sel_faces.end()) mesh_edit.sel_faces.erase(it);
                            else mesh_edit.sel_faces.push_back(fu);
                        }
                    }
                }
            }

            if (viewport_layout != ViewportLayout::Single) {
                ui.pop_clip();
            }
        }

        // Flush the final geometry once a modal drag ends (throttled frames must not lose the last pose).
        if (poly_sync_deferred_ && mesh_edit.op_mode == MeshOpMode::None &&
            std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count() - last_poly_sync_ >=
                (1.0 / 15.0) &&
            selected >= 0 && selected < static_cast<int>(entities.size())) {
            poly_sync_deferred_ = false;
            sync_poly_mesh_to_gpu(entities[static_cast<usize>(selected)], world);
        }

