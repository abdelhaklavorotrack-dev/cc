        // ============================================================ RIGHT PANEL: NOVA STUDIO 1.0 INSPECTOR (EXACT #0e1624 PANEL)
        const f32 rx = W - right_w - pad;
        const f32 ry_top = top_h + pad;
        const f32 insp_h = H - top_h - status_h - pad * 2.0f;
        if (right_panel_open && !viewport_maximized) {
        ui.rect_rounded(rx, ry_top, right_w, insp_h, theme.radius_lg * sc, col_panel, col_border, 1.0f * sc);

        // Top Inspector Tab Strip matching nova-studio.html ("Inspector [x]" | "Properties")
        const f32 insp_tab_h = 34.0f * sc;
        ui.rect(rx + 1.0f * sc, ry_top + insp_tab_h - 1.0f * sc, right_w - 2.0f * sc, 1.0f * sc, col_border);
        {
            // Two real pages: "Inspector" = the selected object (Object, Mesh Editing),
            // "Properties" = world / project settings (Camera, Lighting, Rendering, Physics & Effects).
            const bool props_page = inspector_tab == InspectorTab::Camera || inspector_tab == InspectorTab::Lighting ||
                                    inspector_tab == InspectorTab::Render || inspector_tab == InspectorTab::Physics;
            if (props_page) last_props_tab_ = inspector_tab;
            const f32 itx = rx + 8.0f * sc;
            const f32 ity = ry_top + 4.0f * sc;
            const f32 ith = 26.0f * sc;
            auto page_tab = [&](f32 x, f32 w, renderer::UiIcon ic, std::string_view label, bool active) -> bool {
                const bool hov = !panel_input_blocked && (mx >= x && mx <= x + w && my >= ity && my <= ity + ith);
                if (active) ui.rect_rounded(x, ity, w, ith, theme.radius_md * sc, theme.selected);
                else if (hov) ui.rect_rounded(x, ity, w, ith, theme.radius_md * sc, col_card);
                if (active) ui.rect(x + 8.0f * sc, ity + ith - 2.0f * sc, w - 16.0f * sc, 2.0f * sc, col_accent);
                const Vec4 fg = (active || hov) ? col_text : col_muted;
                ui.icon(ic, x + 13.0f * sc, ity + ith * 0.5f, 12.5f * sc, active ? col_accent : fg);
                ui.text(x + 24.0f * sc, uictx.text_y(ity, ith, theme.font_body * sc), label, theme.font_body * sc, fg);
                return hov && lmb_press && !active;
            };
            if (page_tab(itx, 108.0f * sc, renderer::UiIcon::ListView, "Inspector", !props_page)) sync_tab(InspectorTab::Object);
            if (page_tab(itx + 114.0f * sc, 104.0f * sc, renderer::UiIcon::Settings, "Properties", props_page)) sync_tab(last_props_tab_);
            // Collapse right inspector button
            const f32 clx = rx + right_w - 30.0f * sc;
            const bool hov_cl = !panel_input_blocked && (mx >= clx && mx <= clx + 22.0f * sc && my >= ity && my <= ity + ith);
            if (hov_cl) { ui.rect_rounded(clx, ity, 22.0f * sc, ith, 6.0f * sc, col_card); uictx.set_tooltip("Collapse Inspector"); }
            ui.icon(renderer::UiIcon::Close, clx + 11.0f * sc, ity + ith * 0.5f, 10.0f * sc, hov_cl ? col_text : col_muted);
            if (hov_cl && lmb_press) right_panel_open = false;
        }

        // Slim 36px Vertical Workspace Icon Strip inside Inspector below tab bar
        const f32 rail_r_w = 36.0f * sc;
        const f32 body_y0 = ry_top + insp_tab_h;
        const f32 body_h0 = insp_h - insp_tab_h;
        ui.rect(rx + 1.0f * sc, body_y0, rail_r_w, body_h0 - theme.radius_lg * sc, renderer::ui_alpha(col_chrome, 0.45f));
        ui.rect(rx + rail_r_w, body_y0 + 4.0f * sc, 1.0f * sc, body_h0 - 8.0f * sc, col_border);
        {
            const Vec4 col_violet = theme.domain_camera;
            const Vec4 col_rose = theme.domain_render;
            f32 ty_tab = body_y0 + 8.0f * sc;
            const f32 tsz = 28.0f * sc;
            const f32 tx_tab = rx + 4.0f * sc;
            const bool props_rail = inspector_tab == InspectorTab::Camera || inspector_tab == InspectorTab::Lighting ||
                                    inspector_tab == InspectorTab::Render || inspector_tab == InspectorTab::Physics;
            // The rail lists only the sections of the current page, so a click never jumps to the other page.
            auto rail_tab = [&](renderer::UiIcon ic, InspectorTab t, const Vec4& accent, std::string_view tip) {
                if (uictx.icon_button(tx_tab, ty_tab, tsz, tsz, ic, inspector_tab == t, accent, tip) && inspector_tab != t) sync_tab(t);
                ty_tab += 34.0f * sc;
            };
            if (!props_rail) {
                rail_tab(renderer::UiIcon::Cube, InspectorTab::Object, col_accent, "Details: transform, mesh, material, collision");
                rail_tab(renderer::UiIcon::Grid, InspectorTab::Model, col_model_accent, "Mesh Editing [Tab]: loop cut, extrude, inset, bevel");
            } else {
                rail_tab(renderer::UiIcon::Camera, InspectorTab::Camera, col_violet, "Camera: lens, field of view, depth of field");
                rail_tab(renderer::UiIcon::Sun, InspectorTab::Lighting, col_amber, "Lighting: sun, sky, clouds, atmosphere");
                rail_tab(renderer::UiIcon::Render, InspectorTab::Render, col_rose, "Rendering: ray tracing, path tracing, upscaling");
                rail_tab(renderer::UiIcon::Physics, InspectorTab::Physics, col_green, "Physics & Effects: water, cloth, destruction");
            }
        }

        f32 iy = body_y0 + 10 * sc;
        const f32 ix = rx + rail_r_w + 10 * sc;
        const f32 iw = right_w - rail_r_w - 20 * sc;
        const f32 s3_gap = 6 * sc;
        const f32 s3_w = (iw - s3_gap * 2.0f) / 3.0f;
        const f32 sh_row = 26 * sc;
        const Vec4 cx_col = theme.axis_x, cy_col = theme.axis_y, cz_col = theme.axis_z;
        const Vec4 col_violet = theme.domain_camera;
        const Vec4 col_rose = theme.domain_render;

        // Panel Header
        const char* insp_title = "Details";
        Vec4 title_col = col_accent;
        switch (inspector_tab) {
        case InspectorTab::Object:   insp_title = "Details";       title_col = col_accent; break;
        case InspectorTab::Model:    insp_title = "Mesh Editing"; title_col = col_model_accent; break;
        case InspectorTab::Camera:   insp_title = "Camera"; title_col = col_violet; break;
        case InspectorTab::Lighting: insp_title = "Lighting";       title_col = col_amber;  break;
        case InspectorTab::Render:   insp_title = "Rendering";   title_col = col_rose;   break;
        case InspectorTab::Physics:  insp_title = "Physics & Effects";   title_col = col_green;  break;
        }
        ui.rect_rounded(ix, iy + 1.0f * sc, 3.0f * sc, 13.0f * sc, 1.5f * sc, title_col);
        ui.text(ix + 10.0f * sc, iy, insp_title, theme.font_title * sc, col_text);

        // Inspector search bar (Ctrl+F). Filters the sections of the current page by title or by any
        // property inside them; matching sections open automatically. Esc clears, second Esc leaves the box.
        const f32 filter_y = iy + 21.0f * sc;
        const f32 filter_h = 26.0f * sc;
        if (uictx.text_input_box(9301u, ix, filter_y, iw, filter_h, insp_filter_,
                                 "Search properties...  (Ctrl+F)", input, focused_text_id, true, nullptr, ui_time_sec_)) {
            inspector_scroll_.fill(0.0f); // results always start at the top, whatever page is open
        }
        // Normalised query: lower-case, trimmed, single spaces.
        std::string insp_q;
        for (unsigned char c : insp_filter_) {
            const char lc = static_cast<char>(std::tolower(c));
            if (lc == ' ' || lc == '\t') { if (!insp_q.empty() && insp_q.back() != ' ') insp_q.push_back(' '); }
            else insp_q.push_back(lc);
        }
        while (!insp_q.empty() && insp_q.back() == ' ') insp_q.pop_back();
        // Sections (collapsing_section) filter themselves through the UI context for the rest of this panel.
        uictx.filter = insp_q;
        uictx.filter_keywords = &inspector_section_keywords;
        uictx.filter_learned = &insp_learned_keywords_;
        uictx.filter_hits = 0;
        // Custom (non-section) blocks: every word of the query must appear in their keyword list.
        auto prop_matches = [&](std::string_view keywords) -> bool {
            if (insp_q.empty()) return true;
            const bool hit = renderer::UiCtx::query_matches(insp_q, keywords);
            if (hit) ++uictx.filter_hits;
            return hit;
        };

        // Reserve 58px pinned FrostEd Context Help Footer at bottom of Inspector panel
        const f32 help_h = 58.0f * sc;
        const f32 scroll_top = filter_y + filter_h + 7.0f * sc;
        const f32 scroll_h = std::max(80.0f * sc, (ry_top + insp_h - help_h - 8.0f * sc) - scroll_top);

        if (inspector_tab == InspectorTab::Model) {
            uictx.begin_scroll(ix, scroll_top, iw, scroll_h, inspector_scroll_[5]);

            const f32 m_x0 = uictx.x;
            const f32 m_w0 = uictx.w;
            const f32 mb_h  = 26.0f * sc;
            const f32 m_gap = 5.0f * sc;

            // Top seamless transition bar: Exit to Scene Editor [TAB] + Isolate View [Q]
            {
                const f32 y0 = uictx.y;
                const f32 bw = (m_w0 - m_gap) * 0.56f;
                const f32 iw_b = m_w0 - bw - m_gap;
                if (btn(m_x0, y0, bw, mb_h, "<- Scene [TAB]", false, col_amber, theme.font_label)) {
                    exit_mesh_edit_mode();
                }
                if (btn(m_x0 + bw + m_gap, y0, iw_b, mb_h,
                        mesh_edit.isolate_view ? "Isolate: ON [Q]" : "Isolate [Q]",
                        mesh_edit.isolate_view, col_model_accent, theme.font_label)) {
                    mesh_edit.isolate_view = !mesh_edit.isolate_view;
                    toast(mesh_edit.isolate_view ? "Isolate view on (press Q to show the scene)" : "Isolate View OFF");
                }
                uictx.y += mb_h + 6.0f * sc;
            }

            const bool has_poly = (selected >= 0 && selected < static_cast<int>(entities.size()) &&
                                   entities[static_cast<usize>(selected)].poly_mesh.has_value());
            if (has_poly) {
                CraftEntity& ent = entities[static_cast<usize>(selected)];
                auto& pm = *ent.poly_mesh;
                const usize sel_cnt = (mesh_edit.select_mode == MeshSelectMode::Vertex) ? mesh_edit.sel_verts.size()
                                    : (mesh_edit.select_mode == MeshSelectMode::Edge)   ? mesh_edit.sel_edges.size()
                                                                                        : mesh_edit.sel_faces.size();
                // Mesh stats card
                {
                    const f32 y0 = uictx.y;
                    ui.rect_rounded(m_x0, y0, m_w0, 28.0f * sc, 6.0f * sc, col_card, col_border, 1.0f * sc);
                    const std::string st = std::format("{}  |  V:{}  F:{}  Sel:{}",
                                                       clip_name(ent.name, 12), pm.vertices.size(), pm.faces.size(), sel_cnt);
                    ui.text(m_x0 + 8.0f * sc, y0 + 7.0f * sc, st, theme.font_label * sc, col_text);
                    uictx.y += 33.0f * sc;
                }

                // Selection Mode Bar: 1 VERT | 2 EDGE | 3 FACE
                {
                    const f32 y0 = uictx.y;
                    const f32 bw = (m_w0 - m_gap * 2.0f) / 3.0f;
                    if (btn(m_x0, y0, bw, mb_h, "1 Vert", mesh_edit.select_mode == MeshSelectMode::Vertex, col_model_accent, theme.font_label)) {
                        mesh_edit.select_mode = MeshSelectMode::Vertex;
                        mesh_edit.op_mode = MeshOpMode::None;
                    }
                    if (btn(m_x0 + bw + m_gap, y0, bw, mb_h, "2 Edge", mesh_edit.select_mode == MeshSelectMode::Edge, col_model_accent, theme.font_label)) {
                        mesh_edit.select_mode = MeshSelectMode::Edge;
                        mesh_edit.op_mode = MeshOpMode::None;
                    }
                    if (btn(m_x0 + (bw + m_gap) * 2.0f, y0, bw, mb_h, "3 Face", mesh_edit.select_mode == MeshSelectMode::Face, col_model_accent, theme.font_label)) {
                        mesh_edit.select_mode = MeshSelectMode::Face;
                        mesh_edit.op_mode = MeshOpMode::None;
                    }
                    uictx.y += mb_h + 5.0f * sc;
                }

                // Quick Select All / Clear / Smooth Shading
                {
                    const f32 y0 = uictx.y;
                    const f32 bw = (m_w0 - m_gap * 2.0f) / 3.0f;
                    if (btn(m_x0, y0, bw, 22.0f * sc, "ALL [A]", false, col_card_hi, theme.font_label)) {
                        mesh_edit.clear_selection();
                        if (mesh_edit.select_mode == MeshSelectMode::Vertex) {
                            for (u32 i = 0; i < static_cast<u32>(pm.vertices.size()); ++i) mesh_edit.sel_verts.push_back(i);
                        } else if (mesh_edit.select_mode == MeshSelectMode::Edge) {
                            mesh_edit.sel_edges = pm.unique_edges();
                        } else {
                            for (u32 i = 0; i < static_cast<u32>(pm.faces.size()); ++i) mesh_edit.sel_faces.push_back(i);
                        }
                    }
                    if (btn(m_x0 + bw + m_gap, y0, bw, 22.0f * sc, "Clear", false, col_card_hi, theme.font_label)) {
                        mesh_edit.clear_selection();
                        mesh_edit.op_mode = MeshOpMode::None;
                    }
                    if (btn(m_x0 + (bw + m_gap) * 2.0f, y0, bw, 22.0f * sc,
                            pm.smooth_shading ? "Smooth" : "Flat", pm.smooth_shading, col_green, theme.font_label)) {
                        pm.smooth_shading = !pm.smooth_shading;
                        sync_poly_mesh_to_gpu(ent, world);
                    }
                    uictx.y += 28.0f * sc;
                }

                // Smart normals, sharp edges and live Catmull-Clark subdivision (non-destructive).
                if (uictx.collapsing_section("Shading & Subdivision", renderer::UiIcon::Grid, sec_mod_shading_, col_green)) {
                    bool dirty = false;
                    dirty |= uictx.property_slider(6120, "Auto Smooth", pm.auto_smooth_angle_deg, 0.0f, 180.0f, col_accent, "%.0f deg");
                    f32 lvl = static_cast<f32>(pm.subdivision_levels);
                    if (uictx.property_slider(6121, "Subdiv Level", lvl, 0.0f, 3.0f, col_accent, "%.0f")) {
                        const u32 nl = static_cast<u32>(std::clamp(std::round(lvl), 0.0f, 3.0f));
                        if (nl != pm.subdivision_levels) {
                            pm.subdivision_levels = nl;
                            if (nl > 0) pm.smooth_shading = true;
                            dirty = true;
                        }
                    }
                    const f32 bx = uictx.x;
                    const f32 bw2 = (uictx.w - m_gap) * 0.5f;
                    {
                        const f32 y0 = uictx.y;
                        if (btn(bx, y0, bw2, mb_h, pm.weighted_normals ? "Weighted: ON" : "Weighted: OFF",
                                pm.weighted_normals, col_green, theme.font_label)) {
                            pm.weighted_normals = !pm.weighted_normals;
                            dirty = true;
                        }
                        if (btn(bx + bw2 + m_gap, y0, bw2, mb_h, "Sharp by Angle", false, col_amber, theme.font_label)) {
                            push_mesh_undo(pm);
                            const u32 n = pm.mark_sharp_by_angle(pm.auto_smooth_angle_deg);
                            toast(std::format("Marked {} sharp edges (> {:.0f} deg)", n, pm.auto_smooth_angle_deg));
                            dirty = true;
                        }
                        uictx.y += mb_h + 5.0f * sc;
                    }
                    {
                        const f32 y0 = uictx.y;
                        const f32 bw3 = (uictx.w - m_gap * 2.0f) / 3.0f;
                        const std::vector<renderer::PolyEdge> sel_e = mesh_selected_edges_or_face_edges(pm);
                        if (btn(bx, y0, bw3, mb_h, "Mark Sharp", false, col_amber, theme.font_label)) {
                            if (sel_e.empty()) {
                                toast("Select edges or faces to mark sharp");
                            } else {
                                push_mesh_undo(pm);
                                pm.set_sharp(sel_e, true);
                                dirty = true;
                            }
                        }
                        if (btn(bx + bw3 + m_gap, y0, bw3, mb_h, "Clear Sharp", false, col_card_hi, theme.font_label)) {
                            push_mesh_undo(pm);
                            if (sel_e.empty()) {
                                pm.sharp_edges.clear();
                            } else {
                                pm.set_sharp(sel_e, false);
                            }
                            dirty = true;
                        }
                        if (btn(bx + (bw3 + m_gap) * 2.0f, y0, bw3, mb_h, "Apply Subdiv", false, col_green, theme.font_label)) {
                            if (pm.subdivision_levels == 0) {
                                toast("Set Subdiv Level first");
                            } else {
                                push_mesh_undo(pm);
                                mesh_edit.clear_selection();
                                pm.subdivide_smooth(pm.subdivision_levels);
                                toast(std::format("Applied subdivision ({} faces)", pm.faces.size()));
                                dirty = true;
                            }
                        }
                        uictx.y += mb_h + 5.0f * sc;
                    }
                    if (dirty) request_poly_sync(ent, world);
                }

                // Blender Modeling Tools Section
                if (uictx.collapsing_section("Mesh Tools", renderer::UiIcon::Grid, sec_mod_tools_, col_model_accent)) {
                    const f32 bx = uictx.x;
                    const f32 bw2 = (uictx.w - m_gap) * 0.5f;
                    {
                        const f32 y0 = uictx.y;
                        const bool ex_on = (mesh_edit.op_mode == MeshOpMode::ExtrudeDrag);
                        const bool sc_on = (mesh_edit.op_mode == MeshOpMode::ScaleDrag);
                        if (btn(bx, y0, bw2, mb_h, ex_on ? "Extrude: Drag" : "Extrude [E]", ex_on, col_model_accent, theme.font_label)) {
                            mesh_edit.req_modal_extrude = true;
                        }
                        if (btn(bx + bw2 + m_gap, y0, bw2, mb_h, sc_on ? "Scale: Drag" : "Scale [S]", sc_on, col_model_accent, theme.font_label)) {
                            mesh_edit.req_modal_scale = true;
                        }
                        uictx.y += mb_h + 5.0f * sc;
                    }
                    {
                        const f32 y0 = uictx.y;
                        const bool in_on = (mesh_edit.op_mode == MeshOpMode::InsetDrag);
                        if (btn(bx, y0, bw2, mb_h, in_on ? "Inset: Drag" : "Inset [I]", in_on, col_model_accent, theme.font_label)) {
                            mesh_edit.req_modal_inset = true;
                        }
                        if (btn(bx + bw2 + m_gap, y0, bw2, mb_h, "Subdivide", false, col_green, theme.font_label)) {
                            apply_mesh_subdivide(world);
                        }
                        uictx.y += mb_h + 5.0f * sc;
                    }
                    {
                        const f32 y0 = uictx.y;
                        const bool lc_on = (mesh_edit.op_mode == MeshOpMode::LoopCut);
                        const bool bv_on = (mesh_edit.op_mode == MeshOpMode::BevelDrag);
                        if (btn(bx, y0, bw2, mb_h, lc_on ? "Loop Cut: ON" : "Loop Cut [C+R]", lc_on, col_amber, theme.font_label)) {
                            mesh_edit.op_mode = lc_on ? MeshOpMode::None : MeshOpMode::LoopCut;
                            toast(mesh_edit.op_mode == MeshOpMode::LoopCut
                                      ? "Loop Cut ACTIVE: Hover edge, Scroll for cuts, LMB to slice, ESC to cancel"
                                      : "Loop Cut cancelled");
                        }
                        if (btn(bx + bw2 + m_gap, y0, bw2, mb_h, bv_on ? "Bevel: Drag" : "Bevel [C+B]", bv_on, col_amber, theme.font_label)) {
                            mesh_edit.req_modal_bevel = true;
                        }
                        uictx.y += mb_h + 5.0f * sc;
                    }
                    {
                        const f32 y0 = uictx.y;
                        const f32 bw3 = (uictx.w - m_gap * 2.0f) / 3.0f;
                        if (btn(bx, y0, bw3, 24.0f * sc, "Fill [F]", false, col_green, theme.font_label)) {
                            apply_mesh_fill(world);
                        }
                        if (btn(bx + bw3 + m_gap, y0, bw3, 24.0f * sc, "DEL [X]", false, {0.90f, 0.28f, 0.30f, 1.0f}, theme.font_label)) {
                            apply_mesh_delete(world);
                        }
                        if (btn(bx + (bw3 + m_gap) * 2.0f, y0, bw3, 24.0f * sc, "Undo", !mesh_edit.undo_stack.empty(), col_card_hi, theme.font_label)) {
                            mesh_undo(world);
                        }
                        uictx.y += 29.0f * sc;
                    }
                }

                // Smart Retopology / Remesh (SDF + dual contouring, UV transfer, symmetry)
                if (uictx.collapsing_section("Smart Retopo", renderer::UiIcon::Grid, sec_mod_retopo_, col_green)) {
                    const f32 bx = uictx.x;
                    uictx.property_slider(6110, "Quad Size (0=auto)", mesh_edit.retopo_voxel, 0.0f, 0.30f, col_accent, "%.3f m");
                    f32 ad = mesh_edit.retopo_adaptivity;
                    if (uictx.property_slider(6111, "Adaptivity", ad, 0.0f, 1.0f, col_accent, "%.2f")) {
                        mesh_edit.retopo_adaptivity = std::clamp(ad, 0.0f, 1.0f);
                    }
                    f32 tf = static_cast<f32>(mesh_edit.retopo_target);
                    if (uictx.property_slider(6112, "Target Faces (0=auto)", tf, 0.0f, 30000.0f, col_accent, "%.0f")) {
                        mesh_edit.retopo_target =
                            static_cast<u32>(std::clamp(std::round(tf), 0.0f, 300000.0f));
                    }
                    uictx.toggle_row("Preserve Hard Edges", mesh_edit.retopo_preserve_sharp, col_accent);
                    uictx.toggle_row("Symmetry X", mesh_edit.retopo_symmetry, col_accent);
                    const f32 y0 = uictx.y;
                    if (btn(bx, y0, uictx.w, mb_h, "RETOPOLOGIZE", false, col_green, theme.font_label)) {
                        apply_mesh_retopo(world);
                    }
                    uictx.y += mb_h + 4.0f * sc;
                    const auto& rs = mesh_edit.last_retopo_stats;
                    if (rs.output_faces > 0) {
                        ui.text(bx, uictx.y,
                                std::format("{} quads | {} tris | {:.1f} ms | err {:.2f} mm",
                                            rs.output_quads, rs.output_tris, rs.elapsed_ms,
                                            rs.mean_error * 1000.0f),
                                10.5f * sc, col_muted);
                        uictx.y += 14.0f * sc;
                    }
                }

                // Tool Parameters Section
                if (uictx.collapsing_section("Tool Parameters", renderer::UiIcon::Scale, sec_mod_params_, col_amber)) {
                    uictx.property_slider(6101, "Extrude Dist",   mesh_edit.extrude_dist,    -2.0f, 4.0f, col_accent, "%.2f m");
                    uictx.property_slider(6102, "Inset Width",    mesh_edit.inset_thickness,  0.04f, 0.85f, col_accent, "%.2f");
                    uictx.property_slider(6103, "Inset Depth",    mesh_edit.inset_depth,     -1.0f, 1.0f, col_accent, "%.2f m");
                    uictx.property_slider(6104, "Bevel Width",    mesh_edit.bevel_width,      0.01f, 0.45f, col_accent, "%.3f m");
                    f32 bseg = static_cast<f32>(mesh_edit.bevel_segments);
                    if (uictx.property_slider(6105, "Bevel Segs", bseg, 1.0f, 6.0f, col_accent, "%.0f")) {
                        mesh_edit.bevel_segments = static_cast<u32>(std::clamp(std::round(bseg), 1.0f, 6.0f));
                    }
                    f32 lcuts = static_cast<f32>(mesh_edit.loop_cut_count);
                    if (uictx.property_slider(6106, "Loop Cuts", lcuts, 1.0f, 8.0f, col_accent, "%.0f")) {
                        mesh_edit.loop_cut_count = static_cast<u32>(std::clamp(std::round(lcuts), 1.0f, 8.0f));
                    }
                    uictx.property_slider(6107, "Loop Slide",     mesh_edit.loop_cut_slide,   0.05f, 0.95f, col_accent, "%.2f");
                    f32 scuts = static_cast<f32>(mesh_edit.subdivide_cuts);
                    if (uictx.property_slider(6108, "Subdiv Cuts", scuts, 1.0f, 3.0f, col_accent, "%.0f")) {
                        mesh_edit.subdivide_cuts = static_cast<u32>(std::clamp(std::round(scuts), 1.0f, 3.0f));
                    }
                }
            }

            // Spawn New Editable Primitives (House Block, Cube, Plane, Cylinder)
            if (uictx.collapsing_section("Create Editable Mesh", renderer::UiIcon::Plus, sec_mod_create_, col_green)) {
                const Vec3 fwd_i = math::normalize(cam.target - cam.position);
                Vec3 sp = cam.position + fwd_i * 6.0f;
                sp.y = ground_height_at(sp.x, sp.z);
                const f32 bx = uictx.x;
                const f32 bw2 = (uictx.w - m_gap) * 0.5f;
                {
                    const f32 y0 = uictx.y;
                    if (btn(bx, y0, bw2, mb_h, "+ House Block", false, col_green, theme.font_label)) {
                        spawn_editable_poly(world, "House", renderer::PolyMesh::make_box(4.0f, 3.0f, 4.0f), {sp.x, sp.y + 1.5f, sp.z});
                        enter_mesh_edit_mode(world, sp);
                    }
                    if (btn(bx + bw2 + m_gap, y0, bw2, mb_h, "+ Cube", false, col_accent, theme.font_label)) {
                        spawn_editable_poly(world, "PolyCube", renderer::PolyMesh::make_box(1.5f, 1.5f, 1.5f), {sp.x, sp.y + 0.75f, sp.z});
                        enter_mesh_edit_mode(world, sp);
                    }
                    uictx.y += mb_h + 5.0f * sc;
                }
                {
                    const f32 y0 = uictx.y;
                    if (btn(bx, y0, bw2, mb_h, "+ Plane", false, col_accent, theme.font_label)) {
                        spawn_editable_poly(world, "PolyPlane", renderer::PolyMesh::make_plane(4.0f, 4.0f), {sp.x, sp.y + 0.05f, sp.z});
                        enter_mesh_edit_mode(world, sp);
                    }
                    if (btn(bx + bw2 + m_gap, y0, bw2, mb_h, "+ Cylinder", false, col_accent, theme.font_label)) {
                        spawn_editable_poly(world, "PolyCyl", renderer::PolyMesh::make_cylinder(12, 0.7f, 2.2f), {sp.x, sp.y + 1.1f, sp.z});
                        enter_mesh_edit_mode(world, sp);
                    }
                    uictx.y += mb_h + 5.0f * sc;
                }
            }

            uictx.end_scroll();
        } else if (inspector_tab == InspectorTab::Camera) {
            uictx.begin_scroll(ix, scroll_top, iw, scroll_h, inspector_scroll_[1]);

            if (insp_q.empty()) {
            // Pilot / Exit Cinema Camera Primary Action Bar
            const f32 pb_w = (uictx.w - 5.0f * sc) * 0.65f;
            const f32 rb_w = (uictx.w - 5.0f * sc) - pb_w;
            if (!camera_rig.pilot_camera) {
                if (uictx.button_kind(uictx.x, uictx.y, pb_w, 27.0f * sc, "Pilot Cinema Camera", renderer::UiButtonKind::Primary, false, col_violet, theme.font_label)) {
                    camera_rig.pilot_camera = true;
                    toast(std::format("Piloting Cinema Camera ({:.0f}mm) - press ESC to exit", camera_rig.focal_length_mm));
                }
            } else {
                if (uictx.button_kind(uictx.x, uictx.y, pb_w, 27.0f * sc, "X  Exit Camera [ESC]", renderer::UiButtonKind::Danger, false, col_danger, theme.font_label)) {
                    camera_rig.exit_pilot();
                    toast("Exited Cinema Camera -> Free Editor Viewport");
                }
            }
            if (uictx.button_at(uictx.x + pb_w + 5.0f * sc, uictx.y, rb_w, 27.0f * sc, "Reset", false, col_muted, theme.font_label)) {
                camera_rig.reset_defaults();
                toast("Camera & Lens System reset");
            }
            uictx.y += 32.0f * sc;
            if (uictx.button_kind(uictx.x, uictx.y, uictx.w, 26.0f * sc, "+ Insert New Cine Camera", renderer::UiButtonKind::Secondary, false, col_violet, theme.font_label)) {
                const Vec3 fwd_c = math::normalize(cam.target - cam.position);
                const f32 yaw_d = math::degrees(std::atan2(-fwd_c.x, -fwd_c.z));
                const f32 pit_d = math::degrees(std::asin(std::clamp(fwd_c.y, -0.98f, 0.98f)));
                spawn_cine_camera(world, cam.position + fwd_c * 3.8f, {pit_d, yaw_d, 0.0f});
            }
            uictx.y += 32.0f * sc;

            // Live Optical Telemetry Card
            const auto sspec = renderer::sensor_spec(camera_rig.sensor);
            const f32 vfov_deg = math::degrees(camera_rig.active_fov_y_rad());
            const f32 hfov_deg = math::degrees(renderer::horizontal_fov_from_vertical(camera_rig.active_fov_y_rad(), W / std::max(H, 1.0f)));
            const f32 hyper_m = renderer::hyperfocal_distance_m(camera_rig.focal_length_mm, camera_rig.lens.aperture_fstop, camera_rig.sensor);
            ui.rect_rounded(uictx.x, uictx.y, uictx.w, 40 * sc, 6 * sc, col_card,
                            camera_rig.pilot_camera ? renderer::ui_alpha(theme.domain_camera, 0.55f) : col_border, 1.1f * sc);
            ui.text(uictx.x + 8 * sc, uictx.y + 5 * sc,
                    std::format("{:.0f}mm f/{:.1f}  |  {} ({:.0f}x{:.0f}mm)",
                                camera_rig.focal_length_mm, camera_rig.lens.aperture_fstop, sspec.short_name, sspec.width_mm, sspec.height_mm),
                    theme.font_label * sc, col_text);
            ui.text(uictx.x + 8 * sc, uictx.y + 21 * sc,
                    std::format("vFOV {:.1f} deg | hFOV {:.1f} deg | Hyper {:.1f}m", vfov_deg, hfov_deg, hyper_m),
                    theme.font_caption * sc, col_accent);
            uictx.y += 46.0f * sc;
            } // !searching

            // Section 1: Multi-Lens Prime Kit & Sensor Format
            if (uictx.collapsing_section("Lens & Sensor", renderer::UiIcon::Camera, sec_cam_lenses_, col_violet)) {
                const f32 l7_gap = 3 * sc;
                const f32 l7_w = (uictx.w - l7_gap * 6.0f) / 7.0f;
                for (int li = 0; li < static_cast<int>(renderer::kPrimeLensKit.size()); ++li) {
                    const auto& lp = renderer::kPrimeLensKit[static_cast<usize>(li)];
                    const bool active = (camera_rig.active_preset == li) ||
                                        (std::abs(camera_rig.focal_length_mm - lp.focal_length_mm) < 0.6f);
                    if (uictx.button_at(uictx.x + (l7_w + l7_gap) * static_cast<f32>(li), uictx.y, l7_w, 25 * sc,
                                        std::format("{:.0f}", lp.focal_length_mm), active, col_violet, theme.font_label, lp.role)) {
                        camera_rig.select_prime_lens(li);
                        toast(std::format("Lens: {} {} (f/{:.1f})", lp.label, lp.role, lp.f_stop));
                    }
                }
                uictx.y += 30.0f * sc;

                const std::array<renderer::SensorFormat, 6> fmts = {
                    renderer::SensorFormat::FullFrame35mm, renderer::SensorFormat::Super35Cinema, renderer::SensorFormat::ArriAlexaLF,
                    renderer::SensorFormat::Imax70mm,      renderer::SensorFormat::MicroFourThirds, renderer::SensorFormat::Anamorphic2x
                };
                const f32 sf_gap = 4 * sc;
                const f32 sf_w = (uictx.w - sf_gap * 2.0f) / 3.0f;
                for (int si = 0; si < 6; ++si) {
                    const f32 sx = uictx.x + (sf_w + sf_gap) * static_cast<f32>(si % 3);
                    const f32 sy = uictx.y + (24 * sc + 4 * sc) * static_cast<f32>(si / 3);
                    const auto sp = renderer::sensor_spec(fmts[static_cast<usize>(si)]);
                    if (uictx.button_at(sx, sy, sf_w, 24 * sc, sp.short_name, camera_rig.sensor == fmts[static_cast<usize>(si)], col_accent, theme.font_label, sp.name)) {
                        camera_rig.set_sensor(fmts[static_cast<usize>(si)]);
                        camera_rig.pilot_camera = true;
                    }
                }
                uictx.y += 56.0f * sc;
            }

            // Section 2: Optics, FOV & IMAX Cinema Depth of Field + Auto-Focus + Focus Picker Wand!
            if (uictx.collapsing_section("Field of View & Depth of Field", renderer::UiIcon::Focus, sec_cam_optics_, col_accent)) {
                // Quick 1-click IMAX Bokeh + Auto-Focus + Focus Picker Wand bar!
                const f32 b3_gap = 4.0f * sc;
                const f32 b3_w = (uictx.w - b3_gap * 2.0f) / 3.0f;
                const bool imax_on = camera_rig.pilot_camera && camera_rig.lens.dof_strength > 0.05f;
                if (uictx.button_at(uictx.x, uictx.y, b3_w, 25.0f * sc, imax_on ? "DOF: ON" : "Depth of Field",
                                    imax_on, col_violet, theme.font_label, "Cinematic depth of field (f/1.8, autofocus)")) {
                    if (!imax_on) {
                        camera_rig.pilot_camera = true;
                        camera_rig.lens.dof_strength = 0.78f;
                        camera_rig.lens.aperture_fstop = 1.8f;
                        camera_rig.auto_focus = true;
                        camera_rig.apply_in_play_mode = true;
                        toast("Cinematic depth of field on (f/1.8, continuous autofocus)");
                    } else {
                        camera_rig.lens.dof_strength = 0.0f;
                        camera_rig.focus_pick_mode = false;
                        camera_rig.focus_point_locked = false;
                        toast("Depth of field off");
                    }
                }
                if (uictx.button_at(uictx.x + b3_w + b3_gap, uictx.y, b3_w, 25.0f * sc,
                                    camera_rig.auto_focus ? "AF-C: ON" : "Manual",
                                    camera_rig.auto_focus, col_green, theme.font_label,
                                    "Continuous Cinema Auto-Focus (tracks center subject smoothly)")) {
                    camera_rig.auto_focus = !camera_rig.auto_focus;
                    if (camera_rig.auto_focus) {
                        camera_rig.focus_point_locked = false;
                        camera_rig.focus_point_uv = {0.5f, 0.5f};
                        toast("Cinema Auto-Focus (AF-C) Enabled");
                    } else {
                        toast("Manual Focus Enabled");
                    }
                }
                if (uictx.button_at(uictx.x + (b3_w + b3_gap) * 2.0f, uictx.y, b3_w, 25.0f * sc,
                                    camera_rig.focus_pick_mode ? "Picking..." : "Focus Wand",
                                    camera_rig.focus_pick_mode || camera_rig.focus_point_locked, col_amber, theme.font_label,
                                    "Click anywhere in the 3D viewport to lock sharp focus on that point")) {
                    camera_rig.focus_pick_mode = !camera_rig.focus_pick_mode;
                    camera_rig.pilot_camera = true;
                    if (camera_rig.lens.dof_strength < 0.08f) {
                        camera_rig.lens.dof_strength = 0.78f;
                        camera_rig.lens.aperture_fstop = 1.8f;
                    }
                    toast(camera_rig.focus_pick_mode
                              ? "Focus picker: click anywhere in the viewport to set focus"
                              : "Focus Wand Off");
                }
                uictx.y += 30.0f * sc;

                f32 focal_ui = camera_rig.focal_length_mm;
                if (uictx.property_slider(6001, "Focal Length", focal_ui, 10.0f, 250.0f, col_accent, "%.1f mm")) {
                    camera_rig.set_focal_mm(focal_ui);
                    camera_rig.pilot_camera = true;
                }
                f32 fov_ui = camera_rig.target_fov_y_deg();
                if (uictx.property_slider(6002, "Vertical FOV", fov_ui, 10.0f, 115.0f, col_accent, "%.1f deg")) {
                    camera_rig.set_fov_y_deg(fov_ui);
                    camera_rig.pilot_camera = true;
                }
                if (uictx.property_slider(6003, "Roll / Dutch", camera_rig.roll_deg, -45.0f, 45.0f, col_accent, "%.1f deg")) camera_rig.pilot_camera = true;
                if (uictx.property_slider(6004, "Aperture (f/)", camera_rig.lens.aperture_fstop, 1.2f, 16.0f, col_accent, "f/%.1f")) camera_rig.pilot_camera = true;
                if (uictx.property_slider(6005, "Focus Distance", camera_rig.lens.focus_distance, 0.35f, 80.0f, col_accent, "%.2f m")) {
                    camera_rig.target_focus_distance = camera_rig.lens.focus_distance;
                    camera_rig.auto_focus = false;
                    camera_rig.focus_point_locked = false;
                    camera_rig.pilot_camera = true;
                }
                if (uictx.property_slider(6006, "Bokeh", camera_rig.lens.dof_strength, 0.0f, 1.0f, col_accent, "%.2f")) camera_rig.pilot_camera = true;
                uictx.property_slider(6007, "AF Motor Speed", camera_rig.focus_speed, 1.5f, 18.0f, col_accent, "%.1f");
            }

            // Section 3: Lens Character & Optical FX
            if (uictx.collapsing_section("Lens Effects", renderer::UiIcon::Render, sec_cam_fx_, col_amber)) {
                if (uictx.property_slider(6011, "Vignette", camera_rig.lens.vignette, 0.0f, 0.85f, col_accent, "%.2f")) camera_rig.pilot_camera = true;
                if (uictx.property_slider(6012, "Chrom. Aberration", camera_rig.lens.chromatic_aberration, 0.0f, 1.0f, cx_col, "%.2f")) camera_rig.pilot_camera = true;
                if (uictx.property_slider(6013, "Lens Distortion", camera_rig.lens.distortion, -0.25f, 0.25f, col_accent, "%.2f")) camera_rig.pilot_camera = true;
                if (uictx.property_slider(6014, "Film Grain", camera_rig.lens.film_grain, 0.0f, 1.0f, col_accent, "%.2f")) camera_rig.pilot_camera = true;
            }

            // Section 4: Framing & Composition Guides
            if (uictx.collapsing_section("Framing & Guides", renderer::UiIcon::Grid, sec_cam_frame_, col_accent)) {
                const int asp_click = uictx.segmented_row({"16:9", "1.85", "2.39", "4:3"}, static_cast<int>(camera_rig.aspect), col_accent, 24.0f, theme.font_label);
                if (asp_click >= 0) {
                    camera_rig.aspect = static_cast<renderer::AspectGuide>(asp_click);
                    camera_rig.pilot_camera = true;
                }
                const int g_click = uictx.segmented_row({"OFF", "Thirds", "Gold", "Cross", "Safe"}, static_cast<int>(camera_rig.guide), col_accent, 23.0f, theme.font_label);
                if (g_click >= 0) {
                    camera_rig.guide = static_cast<renderer::CompositionOverlay>(g_click);
                    camera_rig.pilot_camera = true;
                }
                uictx.toggle_row("Use Lens in Play Mode", camera_rig.apply_in_play_mode, col_accent);
            }

            // Section 5: Multi-Camera Rig (Bookmarks C1..C6)
            if (uictx.collapsing_section("Camera Bookmarks", renderer::UiIcon::Layers, sec_cam_rig_, col_green)) {
                const f32 c6_gap = 4 * sc;
                const f32 c6_w = (uictx.w - c6_gap * 5.0f) / 6.0f;
                for (int ci = 0; ci < static_cast<int>(renderer::CameraRig::kSlotCount); ++ci) {
                    const bool occ = camera_rig.slots[static_cast<usize>(ci)].occupied;
                    const bool act = (camera_rig.active_slot == ci && camera_rig.pilot_camera);
                    const std::string clbl = occ ? std::format("C{}*", ci + 1) : std::format("C{}", ci + 1);
                    if (uictx.button_at(uictx.x + (c6_w + c6_gap) * static_cast<f32>(ci), uictx.y, c6_w, 25 * sc, clbl,
                                        act || occ, act ? col_green : (occ ? col_accent : col_muted), theme.font_label,
                                        occ ? "Click to glide to saved camera slot" : "Click to save current camera into this slot")) {
                        if (occ) { cam_slot_recall_req = ci; cam_slot_instant_req = false; }
                        else { cam_slot_save_req = ci; }
                    }
                }
                uictx.y += 30.0f * sc;
                if (uictx.button_at(uictx.x, uictx.y, uictx.w, 24.0f * sc, "Save Current View to Next Slot", false, col_green, theme.font_label)) {
                    int target_slot = (camera_rig.active_slot >= 0) ? camera_rig.active_slot : 0;
                    for (int ci = 0; ci < static_cast<int>(renderer::CameraRig::kSlotCount); ++ci) {
                        if (!camera_rig.slots[static_cast<usize>(ci)].occupied) { target_slot = ci; break; }
                    }
                    cam_slot_save_req = target_slot;
                }
                uictx.y += 28.0f * sc;
            }
            uictx.end_scroll();
        } else if (inspector_tab == InspectorTab::Lighting) {
            uictx.begin_scroll(ix, scroll_top, iw, scroll_h, inspector_scroll_[2]);

            if (uictx.collapsing_section("HDRI Environment", renderer::UiIcon::Sun, sec_sky_hdri_, col_accent)) {
                if (uictx.button_at(uictx.x, uictx.y, uictx.w, 25.0f * sc,
                                    win_hdri_studio_.open ? "Focus 360 HDRI Light Studio" : "Open 360 HDRI Light Studio...",
                                    true, col_amber, theme.font_label)) {
                    open_hdri_studio(true);
                }
                uictx.y += 29.0f * sc;

                // HDRI Library: one click applies an environment (sky + lighting + reflections) and aligns the sun
                if (!hdri_library_scanned_) { ensure_vfs_initialized(); scan_hdri_library(); }
                {
                    const f32 lib_h = 20.0f * sc;
                    ui.text(uictx.x + 2.0f * sc, uictx.text_y(uictx.y, lib_h, theme.font_label * sc),
                            std::format("Library ({})", hdri_library_.size()), theme.font_label * sc, col_muted);
                    const f32 rbw = 64.0f * sc;
                    if (uictx.button_at(uictx.x + uictx.w - rbw, uictx.y, rbw, lib_h, "Rescan", false, col_accent, theme.font_caption)) {
                        scan_hdri_library();
                        toast(std::format("HDRI library: {} environment(s) found", hdri_library_.size()));
                    }
                    uictx.y += lib_h + 4.0f * sc;
                    const std::string active_name = std::filesystem::path(sky.hdri_path).filename().string();
                    if (hdri_library_.empty()) {
                        ui.text(uictx.x + 2.0f * sc, uictx.y, "Drop .hdr / .exr files into the assets folder, then Rescan",
                                theme.font_caption * sc, col_muted);
                        uictx.y += 18.0f * sc;
                    }
                    for (usize hi_i = 0; hi_i < hdri_library_.size(); ++hi_i) {
                        const auto& hp = hdri_library_[hi_i];
                        const std::string nm = hp.filename().string();
                        const bool active = world.has_hdri_environment() && nm == active_name;
                        const f32 rh = 24.0f * sc;
                        const bool hov = uictx.hit_rect(uictx.x, uictx.y, uictx.w, rh);
                        ui.rect_rounded(uictx.x, uictx.y, uictx.w, rh, theme.radius_sm * sc,
                                        active ? theme.selected : (hov ? col_card_hi : col_card),
                                        active ? col_accent : col_border, 1.0f * sc);
                        ui.icon(renderer::UiIcon::Sun, uictx.x + 12.0f * sc, uictx.y + rh * 0.5f, 11.0f * sc,
                                active ? col_amber : col_muted);
                        std::error_code fec;
                        const auto bytes = std::filesystem::file_size(hp, fec);
                        const std::string sz = fec ? std::string() : std::format("{:.1f} MB", static_cast<f64>(bytes) / (1024.0 * 1024.0));
                        const f32 szw = ui.measure_text(sz, theme.font_caption * sc);
                        ui.text(uictx.x + 24.0f * sc, uictx.text_y(uictx.y, rh, theme.font_label * sc),
                                renderer::ui_fit_label(ui, hp.stem().string(), theme.font_label * sc, uictx.w - szw - 40.0f * sc),
                                theme.font_label * sc, active ? col_text : (hov ? col_text : col_muted));
                        ui.text(uictx.x + uictx.w - szw - 8.0f * sc, uictx.text_y(uictx.y, rh, theme.font_caption * sc), sz,
                                theme.font_caption * sc, col_muted);
                        if (hov) uictx.set_tooltip(hp.string());
                        if (hov && lmb_press && !active) (void)load_hdri_file(hp, world, true);
                        uictx.y += rh + 3.0f * sc;
                    }
                    uictx.y += 4.0f * sc;
                }
                const bool has_hdri = world.has_hdri_environment();
                if (has_hdri) {
                    const auto& hi = world.hdri_info();
                    const std::string fname = hdri_studio_.active
                        ? (hdri_studio_.has_external_base ? ("HDRI Studio: " + hdri_studio_.external_name) : "HDRI Studio (360 Softbox)")
                        : std::filesystem::path(sky.hdri_path).filename().string();
                    const std::string badge = std::format("{}  |  {}x{}",
                                                          fname.empty() ? "Active HDRI" : fname,
                                                          hi.width, hi.height);
                    ui.rect_rounded(uictx.x, uictx.y, uictx.w, 22.0f * sc, 5.0f * sc, renderer::ui_alpha(theme.selected, 0.85f));
                    ui.text(uictx.x + 8.0f * sc, uictx.y + 4.5f * sc,
                            renderer::ui_fit_label(ui, badge, theme.font_caption * sc, uictx.w - 16.0f * sc),
                            theme.font_caption * sc, renderer::kNovaStudioTheme.accent_text);
                    uictx.y += 26.0f * sc;

                    const f32 bw3 = (uictx.w - 8.0f * sc) / 3.0f;
                    if (uictx.button_at(uictx.x, uictx.y, bw3, 23.0f * sc, "Load HDRI...", false, col_accent, theme.font_label)) {
                        const auto p = open_hdri_file_dialog();
                        if (!p.empty()) (void)load_hdri_file(p, world, true);
                    }
                    if (uictx.button_at(uictx.x + bw3 + 4.0f * sc, uictx.y, bw3, 23.0f * sc,
                                        hdri_studio_.active ? "Studio Win" : "Match Sun", false, col_amber, theme.font_label)) {
                        if (hdri_studio_.active) {
                            open_hdri_studio(true);
                        } else {
                            match_sun_to_hdri(world);
                            toast("Aligned Sun Direction & Color to HDRI Key Light");
                        }
                    }
                    if (uictx.button_at(uictx.x + 2.0f * (bw3 + 4.0f * sc), uictx.y, bw3, 23.0f * sc, "Clear", false, cx_col, theme.font_label)) {
                        clear_hdri_file(world);
                    }
                    uictx.y += 27.0f * sc;

                    uictx.property_slider(5070, "HDRI Intensity",    sky.hdri_intensity,     0.05f, 6.0f,   col_accent,  "%.2fx");
                    if (uictx.property_slider(5071, "360 Rotation",  sky.hdri_rotation_deg,  0.0f,  360.0f, col_accent, "%.1f deg") &&
                        !hdri_studio_.active) {
                        match_sun_to_hdri(world);
                    }
                    uictx.property_slider(5072, "Backdrop Blur",     sky.hdri_backdrop_blur, 0.0f,  6.0f,   col_accent, "%.2f");
                    uictx.property_slider(5073, "Backdrop Exposure", sky.hdri_bg_brightness, 0.0f,  3.0f,   col_accent,  "%.2fx");
                } else {
                    ui.text(uictx.x + 2.0f * sc, uictx.y + 2.0f * sc,
                            "Supports .hdr .exr (PIZ/ZIP/RLE/Tiled) .pfm .rgbe .dds .png",
                            theme.font_caption * sc, col_muted);
                    uictx.y += 17.0f * sc;
                    if (uictx.button_at(uictx.x, uictx.y, uictx.w, 25.0f * sc,
                                        "Import 360 HDRI / EXR Environment...", true, col_accent, theme.font_label)) {
                        const auto p = open_hdri_file_dialog();
                        if (!p.empty()) (void)load_hdri_file(p, world, true);
                    }
                    uictx.y += 29.0f * sc;
                }
            }
            if (uictx.collapsing_section("Lighting Presets", renderer::UiIcon::Sun, sec_sky_presets_, col_amber)) {
                // Row 1: Day / Golden Hour / Sunset   Row 2: Overcast / Night / Studio / Neutral (ids: see apply_sky_preset)
                static constexpr int kRow1[3] = {1, 0, 2};
                static constexpr int kRow2[4] = {6, 3, 4, 5};
                static constexpr const char* kPresetNames[8] = {"Golden Hour", "Day", "Sunset", "Night", "Studio", "Neutral", "Overcast", "Runway Sunset"};
                const bool env_is_hdri = hdri_studio_.active || world.has_hdri_environment();
                auto row_idx = [&](const int* ids, int n) { if (env_is_hdri) return -1; for (int k = 0; k < n; ++k) if (ids[k] == sky.preset_id) return k; return -1; };
                auto apply_preset_ui = [&](int id) {
                    hdri_studio_.active = false;
                    rose_hdri_uploaded_mode_ = -1;
                    if (world.has_hdri_environment()) world.clear_hdri_environment(); // presets define the sky
                    apply_sky_preset(id);
                    world.invalidate_shadows();
                    world.invalidate_contact_ao();
                    toast(std::format("Lighting preset: {}", kPresetNames[std::clamp(id, 0, 7)]));
                };
                const int pr1 = uictx.segmented_row({"Day", "Golden Hour", "Sunset"}, row_idx(kRow1, 3),
                                                    col_accent, 25.0f, theme.font_label);
                if (pr1 >= 0) apply_preset_ui(kRow1[pr1]);
                const int pr2 = uictx.segmented_row({"Overcast", "Night", "Studio", "Neutral"}, row_idx(kRow2, 4),
                                                    col_accent, 25.0f, theme.font_label);
                if (pr2 >= 0) apply_preset_ui(kRow2[pr2]);
                // Signature look: sunset sky + wet runway floor + lens vignette in one click
                if (btn(uictx.x, uictx.y, uictx.w, 26.0f * sc, "Runway Sunset  (sky + wet floor + grade)", sky.preset_id == 7, col_amber, theme.font_label)) {
                    apply_preset_ui(7);
                    camera_rig.lens.vignette = 0.25f;
                    if (find_default_floor() >= 0) toggle_floor_style(world, 2);
                }
                uictx.y += 30.0f * sc;
            }
            if (uictx.collapsing_section("Sun & Time of Day", renderer::UiIcon::Sun, sec_sky_sun_, col_amber)) {
                const int tod = uictx.segmented_row({"Noon", "Golden", "Sunset", "Twilight", "Night"}, -1, col_accent, 23.0f, theme.font_label);
                if (tod >= 0) {
                    // By sun elevation (noon, 9, 1.5, -4 deg), so the buttons mean the same thing for any orbit tilt
                    const f32 hrs[5] = {12.0f, hour_for_sun_elevation(9.0f, sky.sun_tilt), hour_for_sun_elevation(1.5f, sky.sun_tilt),
                                        hour_for_sun_elevation(-4.0f, sky.sun_tilt), 22.50f};
                    sky.sun_hour = hrs[tod];
                    sky.dynamic_360_sky = true;
                    hdri_studio_.active = false;
                    sky.hdri_path.clear();
                    if (world.has_hdri_environment()) world.clear_hdri_environment();
                    if (sky.preset_id == 4 || sky.preset_id == 5) sky.preset_id = 0;
                    world.invalidate_shadows();
                    const char* tnames[5] = {"Noon", "Golden hour", "Sunset", "Twilight", "Night"};
                    toast(std::format("Time of day: {} ({:02d}:{:02d})", tnames[tod], static_cast<int>(sky.sun_hour),
                                      static_cast<int>(std::fmod(sky.sun_hour, 1.0f) * 60.0f)));
                }
                uictx.property_slider(5001, "Time of Day (24h)",   sky.sun_hour,    0.0f, 24.0f,  col_accent,  "%.2f h");
                uictx.property_slider(5006, "360 Compass Azimuth", sky.sun_azimuth, 0.0f, 360.0f, col_accent, "%.1f deg");
                uictx.property_slider(5007, "Sun Orbit Tilt",      sky.sun_tilt,   15.0f, 88.0f,  col_accent, "%.1f deg");
                const f32 bw2 = (uictx.w - 4.0f * sc) * 0.5f;
                if (uictx.button_at(uictx.x, uictx.y, bw2, 22.0f * sc,
                                    sky.dynamic_360_sky ? "360 Auto-Light: ON" : "360 Auto-Light: OFF",
                                    sky.dynamic_360_sky, col_green, theme.font_label)) {
                    sky.dynamic_360_sky = !sky.dynamic_360_sky;
                    if (sky.dynamic_360_sky) {
                        hdri_studio_.active = false;
                        sky.hdri_path.clear();
                        if (world.has_hdri_environment()) world.clear_hdri_environment();
                    }
                }
                if (uictx.button_at(uictx.x + bw2 + 4.0f * sc, uictx.y, bw2, 22.0f * sc,
                                    sky.animate_day_cycle ? "24h Orbit: LIVE" : "Play 24h Orbit",
                                    sky.animate_day_cycle, col_amber, theme.font_label)) {
                    sky.animate_day_cycle = !sky.animate_day_cycle;
                }
                uictx.y += 26.0f * sc;
                if (sky.animate_day_cycle) {
                    uictx.property_slider(5008, "Orbit Speed (h/s)", sky.day_cycle_speed, 0.05f, 3.0f, col_accent, "%.2f");
                }
                const f32 prev_si = sky.sun_intensity;
                const Vec3 prev_sc = sky.sun_color;
                uictx.property_slider(5002, "Sun Intensity",   sky.sun_intensity, 0.0f, 12.0f, col_accent, "%.2f");
                uictx.property_slider(5074, "Sun Size / Softness", sky.sun_softness, 0.00465f, 0.12f, col_accent, "%.4f");
                uictx.property_slider(5075, "Shadow Samples Per Pixel", sky.shadow_samples, 1.0f, 16.0f, col_accent, "%.0f");
                sky.shadow_samples = std::round(sky.shadow_samples);
                uictx.property_slider(5003, "Sun Red",         sky.sun_color.x, 0.1f, 1.2f, cx_col, "%.2f");
                uictx.property_slider(5004, "Sun Green",       sky.sun_color.y, 0.1f, 1.2f, cy_col, "%.2f");
                uictx.property_slider(5005, "Sun Blue",        sky.sun_color.z, 0.1f, 1.2f, cz_col, "%.2f");
                if (std::abs(sky.sun_intensity - prev_si) > 1e-4f ||
                    std::abs(sky.sun_color.x - prev_sc.x) > 1e-4f ||
                    std::abs(sky.sun_color.y - prev_sc.y) > 1e-4f ||
                    std::abs(sky.sun_color.z - prev_sc.z) > 1e-4f) {
                    sky.dynamic_360_sky = false; // user took manual RGB/intensity control
                }
            }
            if (uictx.collapsing_section("Sky Colour", renderer::UiIcon::Layers, sec_sky_colors_, col_accent)) {
                uictx.property_slider(5011, "Zenith R",  sky.sky_zenith.x,  0.0f, 0.8f, cx_col, "%.2f");
                uictx.property_slider(5012, "Zenith G",  sky.sky_zenith.y,  0.0f, 0.8f, cy_col, "%.2f");
                uictx.property_slider(5013, "Zenith B",  sky.sky_zenith.z,  0.0f, 1.0f, cz_col, "%.2f");
                uictx.property_slider(5014, "Horizon R", sky.sky_horizon.x, 0.0f, 1.0f, cx_col, "%.2f");
                uictx.property_slider(5015, "Horizon G", sky.sky_horizon.y, 0.0f, 1.0f, cy_col, "%.2f");
                uictx.property_slider(5016, "Horizon B", sky.sky_horizon.z, 0.0f, 1.0f, cz_col, "%.2f");
            }
            if (uictx.collapsing_section("Volumetric Clouds", renderer::UiIcon::Sun, sec_sky_clouds_, col_accent)) {
                const int cl_p = uictx.segmented_row({"Clear", "Puffs", "Dramatic", "Storm"}, -1, col_accent, 22.0f, theme.font_label);
                if (cl_p == 0) {
                    sky.cloud_coverage = 0.08f; sky.cloud_size = 0.85f; sky.cloud_spread = 0.70f; sky.cloud_altitude = 3.20f; sky.cloud_density = 0.65f;
                    toast("Clouds: Clear Sky");
                } else if (cl_p == 1) {
                    sky.cloud_coverage = 0.44f; sky.cloud_size = 0.68f; sky.cloud_spread = 1.65f; sky.cloud_altitude = 2.60f; sky.cloud_density = 0.85f;
                    toast("Clouds: Scattered Fair-Weather Puffs");
                } else if (cl_p == 2) {
                    sky.cloud_coverage = 0.56f; sky.cloud_size = 1.35f; sky.cloud_spread = 0.90f; sky.cloud_altitude = 2.40f; sky.cloud_density = 1.15f;
                    toast("Clouds: Dramatic Monumental Cumulus");
                } else if (cl_p == 3) {
                    sky.cloud_coverage = 0.84f; sky.cloud_size = 1.90f; sky.cloud_spread = 1.25f; sky.cloud_altitude = 1.75f; sky.cloud_density = 1.95f;
                    toast("Clouds: Dense Storm Front");
                }
                uictx.property_slider(5026, "Cloud Coverage", sky.cloud_coverage, 0.00f, 1.00f, col_accent,  "%.2f");
                uictx.property_slider(5040, "Cloud Size",     sky.cloud_size,     0.35f, 3.00f, col_accent, "%.2fx");
                uictx.property_slider(5041, "Cloud Spread",   sky.cloud_spread,   0.25f, 2.50f, col_accent,  "%.2fx");
                uictx.property_slider(5042, "Cloud Altitude", sky.cloud_altitude, 1.00f, 6.50f, col_accent, "%.2f km");
                uictx.property_slider(5043, "Cloud Density",  sky.cloud_density,  0.30f, 2.50f, col_accent,   "%.2fx");
            }
            if (uictx.collapsing_section("Atmosphere & Weather", renderer::UiIcon::Render, sec_sky_atmo_, col_green)) {
                uictx.property_slider(5017, "Air (Rayleigh)", sky.atmo_air,       0.10f, 2.50f, col_accent, "%.2f");
                uictx.property_slider(5018, "Dust (Mie Haze)",sky.atmo_dust,      0.02f, 2.50f, col_accent,  "%.2f");
                uictx.property_slider(5019, "Ozone Belt",     sky.atmo_ozone,     0.00f, 4.00f, col_accent, "%.2f");
                uictx.property_slider(5020, "Sky Dome Gain",  sky.sky_gain,       0.3f,  3.5f,  col_accent, "%.2f");
                uictx.property_slider(5021, "Ambient Fill",  sky.ambient,     0.05f, 1.2f, col_accent, "%.2f");
                uictx.property_slider(5022, "Fog Density",   sky.fog_density, 0.0f, 0.0040f, col_accent, "%.5f");
                if (uictx.button_at(uictx.x, uictx.y, uictx.w, 22.0f * sc,
                                    sky.fog_density <= 1e-6f ? "Air: Crystal Clear (Fog OFF)" : "Clear Air (Set Fog = 0)",
                                    sky.fog_density <= 1e-6f, col_green, theme.font_label)) {
                    sky.fog_density = (sky.fog_density <= 1e-6f) ? 0.00045f : 0.0f;
                }
                uictx.y += 26.0f * sc;
                uictx.property_slider(5024, "Bloom Glow",    sky.bloom,       0.0f, 0.5f, col_accent, "%.2f");
                uictx.property_slider(5081, "Horizon Sky AO",sky.contact_ao_strength, 0.0f, 1.5f, col_green, "%.2f");
                uictx.property_slider(5082, "Wear: Edge Chip",   sky.weather_edge_wear,    0.0f, 1.5f, col_amber, "%.2f");
                uictx.property_slider(5083, "Wear: Rain Streaks",sky.weather_rain_streaks, 0.0f, 1.5f, col_amber, "%.2f");
                uictx.property_slider(5084, "Wear: Ground Dirt", sky.weather_ground_dirt,  0.0f, 1.5f, col_amber, "%.2f");
                uictx.property_slider(5085, "Wear: Cavity Grime",sky.weather_cavity_grime, 0.0f, 1.5f, col_amber, "%.2f");
            }
            if (uictx.collapsing_section("Cinema Color Grading", renderer::UiIcon::Sun, sec_sky_post_, col_amber)) {
                const int lp = uictx.segmented_row({"NOVA", "Daylight", "Kodak 2383", "Neutral"}, color_look_id_, col_amber, 24.0f, theme.font_caption);
                if (lp == 0) { // NOVA Cinema: ARRI/AgX signature balance, black-anchored shadow recovery, crisp 18% pivot
                    color_look_id_ = 0;
                    sky.auto_exposure = 0.35f; sky.lumina_living = 0.22f; sky.temperature = 0.04f; sky.tint = 0.0f;
                    sky.contrast = 1.04f; sky.shadow_lift = 0.10f; sky.tonemap_mode = 3; sky.saturation = 1.02f;
                    toast("Cinema Look: NOVA (ARRI / AgX Signature)");
                } else if (lp == 1) { // Natural D65 Daylight (pure AgX — crisp neutral whites, zero ACES orange skew)
                    color_look_id_ = 1;
                    sky.auto_exposure = 0.30f; sky.lumina_living = 0.10f; sky.temperature = 0.00f; sky.tint = 0.0f;
                    sky.contrast = 1.02f; sky.shadow_lift = 0.12f; sky.tonemap_mode = 0; sky.saturation = 1.02f;
                    toast("Cinema Look: Natural Daylight (D65 AgX)");
                } else if (lp == 2) { // Kodak 2383 35mm Print Film (rich subtractive density + warm highlights + slate shadows)
                    color_look_id_ = 2;
                    sky.auto_exposure = 0.35f; sky.lumina_living = 0.45f; sky.temperature = 0.08f; sky.tint = 0.02f;
                    sky.contrast = 1.12f; sky.shadow_lift = 0.08f; sky.tonemap_mode = 3; sky.saturation = 1.04f;
                    toast("Cinema Look: Kodak 2383 (35mm Film Print)");
                } else if (lp == 3) { // Pure Technical LookDev (Khronos PBR Neutral, zero color grade)
                    color_look_id_ = 3;
                    sky.auto_exposure = 0.0f; sky.lumina_living = 0.0f; sky.temperature = 0.0f; sky.tint = 0.0f;
                    sky.contrast = 1.00f; sky.shadow_lift = 0.0f; sky.tonemap_mode = 2; sky.saturation = 1.00f;
                    toast("Cinema Look: Neutral (Khronos PBR Reference)");
                }
                // Display order NOVA | AgX | ACES | Neutral  <->  tonemap ids 3 | 0 | 1 | 2
                const int tm_sel = (sky.tonemap_mode == 3) ? 0 : sky.tonemap_mode + 1;
                const int tm = uictx.segmented_row({"NOVA", "AgX", "ACES", "Neutral"}, tm_sel, col_accent, 23.0f, theme.font_label);
                if (tm >= 0) {
                    sky.tonemap_mode = (tm == 0) ? 3 : tm - 1;
                    color_look_id_ = -1;
                }
                const f32 ev_disp = std::log2(std::max(sky.exposure, 0.01f));
                const std::string exp_lbl = std::format("Exposure ({:+.1f} EV)", ev_disp);
                const f32 kelvin_disp = std::clamp(6500.0f * std::exp2(-sky.temperature * 0.85f), 2500.0f, 14000.0f);
                const std::string wb_lbl = std::format("White Bal ({:.0f}K)", kelvin_disp);
                uictx.property_slider(5023, exp_lbl.c_str(),     sky.exposure,      0.20f, 3.00f, col_amber,  "%.2f");
                bool custom_grade = false;
                custom_grade |= uictx.property_slider(5030, "Auto Exposure",       sky.auto_exposure, 0.0f, 1.0f, col_accent, "%.2f");
                custom_grade |= uictx.property_slider(5031, "Film Print (2383)",   sky.lumina_living, 0.0f, 1.0f, col_amber,  "%.2f");
                custom_grade |= uictx.property_slider(5032, "Shadow Recovery",     sky.shadow_lift,   0.0f, 1.0f, col_accent, "%.2f");
                custom_grade |= uictx.property_slider(5033, wb_lbl.c_str(),        sky.temperature,  -1.0f, 1.0f, col_amber,  "%.2f");
                custom_grade |= uictx.property_slider(5034, "Tint (G / M)",        sky.tint,         -1.0f, 1.0f, col_accent, "%.2f");
                custom_grade |= uictx.property_slider(5035, "Contrast (18% Pivot)",sky.contrast,      0.7f, 1.4f, col_accent, "%.2f");
                custom_grade |= uictx.property_slider(5025, "Saturation",          sky.saturation,    0.5f, 1.6f, col_accent, "%.2f");
                if (custom_grade) color_look_id_ = -1;
            }
            uictx.end_scroll();
        } else if (inspector_tab == InspectorTab::Render) {
            uictx.begin_scroll(ix, scroll_top, iw, scroll_h, inspector_scroll_[3]);

            // ---- 1. Render Mode: exactly one renderer is active; everything below adapts to it.
            const RenderMode cur_mode = render_mode_of(render_controls);
            if (uictx.collapsing_section("Render Mode", renderer::UiIcon::Render, sec_rnd_rt_, col_rose)) {
                const int rm_c = uictx.segmented_row({"Raster", "Hybrid RT", "Pure RT", "Path Trace", "NextGen"},
                                                     static_cast<int>(cur_mode),
                                                     cur_mode == RenderMode::NextGenPT ? theme.domain_physics : col_amber,
                                                     26.0f, theme.font_caption);
                if (rm_c >= 0 && rm_c != static_cast<int>(cur_mode)) {
                    const RenderMode nm = static_cast<RenderMode>(rm_c);
                    set_render_mode(render_controls, nm);
                    if (nm == RenderMode::PathTracing && !world.path_tracing_ready()) {
                        toast("Path Tracing PSOs compiling in background - Hybrid RT stays live until ready");
                    } else {
                        toast(std::format("Render: {} - {}", render_mode_name(nm), render_mode_summary(nm)));
                    }
                }
                {
                    const RenderMode m = render_mode_of(render_controls);
                    ui.text(uictx.x + 2.0f * sc, uictx.y,
                            renderer::ui_fit_label(ui, render_mode_summary(m), theme.font_caption * sc, uictx.w - 4.0f * sc),
                            theme.font_caption * sc, theme.muted_text);
                    uictx.y += 18.0f * sc;
                }
                // Active status banner (only ONE renderer is active at a time)
                if (render_controls.nextgen_pt) {
                    const std::string ng_info = render_controls.nextgen_furnace
                        ? std::format("White Furnace (Auto-Ref): {} SPP", render_controls.nextgen_spp_display)
                        : (render_controls.pt_denoise
                               ? std::format("{} | {} bounces | [Ctrl+F10 exit]",
                                             render_controls.nextgen_dlss_rr_active ? "NextGen DLSS-RR" : "NextGen SVGF",
                                             render_controls.pt_max_bounces)
                               : std::format("NextGen Reference: {} SPP ({}/frame)",
                                             render_controls.nextgen_spp_display, render_controls.pt_samples_per_frame));
                    ui.rect_rounded(uictx.x, uictx.y, uictx.w, 21.0f * sc, 5.0f * sc, renderer::ui_alpha(theme.selected, 0.85f));
                    ui.text(uictx.x + 8.0f * sc, uictx.y + 4.0f * sc,
                            renderer::ui_fit_label(ui, ng_info, theme.font_caption * sc, uictx.w - 16.0f * sc),
                            theme.font_caption * sc, theme.domain_physics);
                    uictx.y += 25.0f * sc;
                } else if (render_controls.path_tracing) {
                    const std::string spp_line = render_controls.pt_denoise
                        ? std::format("Active: {} | {} SPP | {} bounces",
                                      (render_controls.upscaler == renderer::Upscaler::DLSS && world.dlss_supported())
                                          ? "DLSS Ray Reconstruction" : "Real-Time PT + CARR",
                                      world.stats().pt_samples, render_controls.pt_max_bounces)
                        : std::format("Cycles Clean (RGBA32F): {} SPP ({}/frame)",
                                      world.stats().pt_samples, render_controls.pt_samples_per_frame);
                    ui.rect_rounded(uictx.x, uictx.y, uictx.w, 21.0f * sc, 5.0f * sc, renderer::ui_alpha(theme.selected, 0.85f));
                    ui.text(uictx.x + 8.0f * sc, uictx.y + 4.0f * sc,
                            renderer::ui_fit_label(ui, spp_line, theme.font_caption * sc, uictx.w - 16.0f * sc),
                            theme.font_caption * sc, col_amber);
                    uictx.y += 25.0f * sc;
                }
            }

            // Shared numeric field helper (drag horizontally to scrub, Shift = fine, click to type)
            auto rt_field = [&](u32 fid, const char* label, f32& val, f32 speed, f32 lo, f32 hi, const char* fmt, const char* tip) {
                const f32 fh = 24.0f * sc;
                const f32 lw = uictx.w * 0.43f;
                ui.text(uictx.x + 2.0f * sc, uictx.text_y(uictx.y, fh, theme.font_label * sc),
                        renderer::ui_fit_label(ui, label, theme.font_label * sc, lw - 8.0f * sc),
                        theme.font_label * sc, theme.muted_text);
                const bool ch = uictx.numeric_field(fid, uictx.x + lw, uictx.y, uictx.w - lw, fh, "", col_accent, val,
                                                    speed, lo, hi, fmt, input, focused_text_id, num_edit_buf_, num_edit_id_,
                                                    ui_time_sec_, label, tip);
                uictx.y += fh + 5.0f * sc;
                return ch;
            };

            // ---- 2. Lighting Quality: only the controls of the active mode.
            if (uictx.collapsing_section("Lighting Quality", renderer::UiIcon::Sun, sec_rnd_quality_, col_amber)) {
                const RenderMode m = render_mode_of(render_controls);
                if (m == RenderMode::NextGenPT) {
                    if (world.dlss_supported()) {
                        const int ng_mode = !render_controls.pt_denoise ? 0 : (render_controls.nextgen_dlss_rr ? 2 : 1);
                        const int ng_c = uictx.segmented_row({"Reference", "SVGF", "DLSS-RR"}, ng_mode,
                                                             theme.domain_physics, 25.0f, theme.font_caption);
                        if (ng_c == 0) {
                            render_controls.pt_denoise = false;
                            toast("NextGen: Unbiased Reference PT (1024-bounce progressive)");
                        } else if (ng_c == 1) {
                            render_controls.pt_denoise = true;
                            render_controls.nextgen_dlss_rr = false;
                            toast("NextGen: Real-Time SVGF Denoiser");
                        } else if (ng_c == 2) {
                            render_controls.pt_denoise = true;
                            render_controls.nextgen_dlss_rr = true;
                            toast("NextGen: NVIDIA DLSS Ray Reconstruction (neural denoiser + upscaler)");
                        }
                        if (render_controls.nextgen_dlss_rr && render_controls.pt_denoise) {
                            // Trace resolution: path tracing cost follows the pixel count (Balanced ~1/3 of Native).
                            const int rq = uictx.segmented_row({"Native", "Quality", "Balanced", "Perf", "Ultra"},
                                                               static_cast<int>(std::min(render_controls.nextgen_rr_quality, 4u)),
                                                               theme.domain_physics, 25.0f, theme.font_caption);
                            if (rq >= 0 && rq <= 4) {
                                render_controls.nextgen_rr_quality = static_cast<u32>(rq);
                                static constexpr const char* kRqMsg[5] = {
                                    "DLSS-RR Native: every pixel traced (heaviest)",
                                    "DLSS-RR Quality: 67% resolution traced, upscaled",
                                    "DLSS-RR Balanced: 58% resolution traced, upscaled",
                                    "DLSS-RR Performance: 50% resolution traced, upscaled",
                                    "DLSS-RR Ultra Performance: 33% resolution traced, upscaled"};
                                toast(kRqMsg[rq]);
                            }
                        }
                    } else {
                        uictx.toggle_row("Real-Time SVGF Denoiser [Shift+F10]", render_controls.pt_denoise, theme.domain_physics);
                    }
                    if (render_controls.pt_denoise && !render_controls.nextgen_furnace) {
                        f32 bounces_f = static_cast<f32>(render_controls.pt_max_bounces);
                        if (rt_field(5301u, "PT Bounces", bounces_f, 0.05f, 1.0f, 8.0f, "%.0f", "Indirect light bounces in NextGen Real-Time mode (1-8).")) {
                            render_controls.pt_max_bounces = static_cast<u32>(std::clamp(std::lround(bounces_f), 1L, 8L));
                        }
                    } else {
                        f32 sppf_f = static_cast<f32>(render_controls.pt_samples_per_frame);
                        if (rt_field(5308u, "Reference SPP / Frame", sppf_f, 0.05f, 1.0f, 16.0f, "%.0f", "Samples per pixel per frame in Unbiased Reference mode (1-16).")) {
                            render_controls.pt_samples_per_frame = static_cast<u32>(std::clamp(std::lround(sppf_f), 1L, 16L));
                        }
                    }
                    const Vec4 col_vol_cyan{0.15f, 0.85f, 0.96f, 1.0f};
                    uictx.toggle_row("Smart Volume PT (Focus)", render_controls.nextgen_smart_vol, col_vol_cyan);
                    if (render_controls.nextgen_smart_vol) {
                        const int sv_m = uictx.segmented_row({"Camera Cone", "Selected Actor"},
                                                             static_cast<int>(render_controls.nextgen_smart_vol_mode),
                                                             col_vol_cyan, 23.0f, theme.font_caption);
                        if (sv_m >= 0) render_controls.nextgen_smart_vol_mode = static_cast<u32>(sv_m);
                        rt_field(5310u, "Focus Radius (m)", render_controls.nextgen_smart_vol_radius, 0.1f, 2.0f, 60.0f, "%.1f m",
                                 "3D radius getting 100% full-bounce Path Tracing priority (default 10m).");
                        if (render_controls.nextgen_smart_vol_mode == 0u) {
                            rt_field(5311u, "Cone Angle (deg)", render_controls.nextgen_smart_vol_cone, 0.5f, 30.0f, 360.0f, "%.0f deg",
                                     "Forward cone angle from camera getting full PT quality (default 120 deg).");
                        }
                        uictx.toggle_row("Hero 2x SPP Inside", render_controls.nextgen_smart_vol_2x, col_vol_cyan);
                        uictx.toggle_row("Show 3D Zone Ring", render_controls.nextgen_smart_vol_preview, col_vol_cyan);
                    }
                    uictx.toggle_row("White Furnace (<1% check)", render_controls.nextgen_furnace, theme.domain_physics);
                    const int mis_c = uictx.segmented_row({"MIS Balanced", "Light Only", "BSDF Only"},
                                                          static_cast<int>(render_controls.nextgen_mis),
                                                          theme.domain_physics, 23.0f, theme.font_caption);
                    if (mis_c >= 0) render_controls.nextgen_mis = static_cast<u32>(mis_c);
                    if (uictx.button_at(uictx.x, uictx.y, uictx.w, 24.0f * sc, "Reset NextGen Settings", false, col_muted, theme.font_label)) {
                        render_controls.pt_max_bounces = 5u;
                        render_controls.pt_samples_per_frame = 4u;
                        render_controls.nextgen_dlss_rr = true;
                        render_controls.nextgen_furnace = false;
                        render_controls.nextgen_mis = 0u;
                        render_controls.nextgen_smart_vol = false;
                        render_controls.nextgen_smart_vol_mode = 0u;
                        render_controls.nextgen_smart_vol_radius = 10.0f;
                        render_controls.nextgen_smart_vol_cone = 120.0f;
                        render_controls.nextgen_smart_vol_2x = false;
                        render_controls.nextgen_smart_vol_preview = false;
                    }
                    uictx.y += 30.0f * sc;
                } else if (m == RenderMode::PathTracing) {
                    // Denoiser: Reference (unbiased, converges when still) / Real-Time / Smart CARR / DLSS-RR
                    const bool rr_ok = world.dlss_supported();
                    const bool rr_on = rr_ok && render_controls.pt_denoise && render_controls.upscaler == renderer::Upscaler::DLSS;
                    const int dn_idx = !render_controls.pt_denoise ? 0 : (rr_on ? 3 : (render_controls.pt_restore ? 2 : 1));
                    const int dn_c = rr_ok ? uictx.segmented_row({"Reference", "Real-Time", "Smart", "DLSS-RR"}, dn_idx, col_rose, 25.0f, theme.font_caption)
                                           : uictx.segmented_row({"Reference", "Real-Time", "Smart"}, dn_idx, col_rose, 25.0f, theme.font_caption);
                    if (dn_c == 0) {
                        render_controls.pt_denoise = false;
                        render_controls.pt_samples_per_frame = std::max(render_controls.pt_samples_per_frame, 4u);
                        render_controls.upscaler = renderer::Upscaler::Off;
                        toast("Path Tracing: Reference (unbiased, keep the camera still to converge)");
                    } else if (dn_c == 1 || dn_c == 2) {
                        render_controls.pt_denoise = true;
                        render_controls.pt_restore = (dn_c == 2);
                        if (render_controls.upscaler == renderer::Upscaler::DLSS) render_controls.upscaler = renderer::Upscaler::Off;
                    } else if (dn_c == 3) {
                        render_controls.pt_denoise = true;
                        render_controls.pt_restore = true;
                        render_controls.upscaler = renderer::Upscaler::DLSS;
                        render_controls.upscale_quality = renderer::UpscaleQuality::Native;
                        toast("Path Tracing: DLSS Ray Reconstruction (native resolution)");
                    }
                    f32 bounces_f = static_cast<f32>(render_controls.pt_max_bounces);
                    if (rt_field(5301u, "Bounces", bounces_f, 0.05f, 1.0f, 8.0f, "%.0f", "Indirect light bounces of the path tracer (1-8).")) {
                        render_controls.pt_max_bounces = static_cast<u32>(std::clamp(std::lround(bounces_f), 1L, 8L));
                    }
                    if (render_controls.pt_denoise) {
                        f32 mb_f = static_cast<f32>(render_controls.pt_motion_bounces);
                        if (rt_field(5307u, "Bounces In Motion", mb_f, 0.03f, 1.0f, 7.0f, "%.0f", "Bounces while moving (7 = matches still image, no flash).")) {
                            render_controls.pt_motion_bounces = static_cast<u32>(std::clamp(std::lround(mb_f), 1L, 7L));
                        }
                        rt_field(5306u, "Firefly Clamp", render_controls.pt_firefly_clamp, 0.02f, 0.0f, 31.0f, "%.2f", "Caps rare white dots around glass (lower = cleaner, 0 = off).");
                    } else {
                        f32 sppf_f = static_cast<f32>(render_controls.pt_samples_per_frame);
                        if (rt_field(5308u, "Samples / Frame", sppf_f, 0.05f, 1.0f, 8.0f, "%.0f", "Samples per pixel per frame in Reference mode (1-8).")) {
                            render_controls.pt_samples_per_frame = static_cast<u32>(std::clamp(std::lround(sppf_f), 1L, 8L));
                        }
                    }
                    rt_field(5302u, "GI Intensity", render_controls.rt_indirect, 0.01f, 0.0f, 5.0f, "%.2f", "Scale of indirect sky + bounce light.");
                    if (uictx.button_at(uictx.x, uictx.y, uictx.w, 24.0f * sc, "Reset Path Tracing", false, col_muted, theme.font_label)) {
                        render_controls.pt_max_bounces = 5u;
                        render_controls.pt_samples_per_frame = 4u;
                        render_controls.pt_firefly_clamp = 3.0f;
                        render_controls.pt_motion_bounces = 7u;
                        render_controls.rt_indirect = 1.0f;
                    }
                    uictx.y += 30.0f * sc;
                } else if (m == RenderMode::HybridRT || m == RenderMode::PureRT) {
                    const bool pure = (m == RenderMode::PureRT);
                    // Shadows
                    f32 spp_f = sky.shadow_samples;
                    if (rt_field(5309u, pure ? "Shadow Rays (min 4)" : "Shadow Rays / Pixel", spp_f, 0.05f, 1.0f, 16.0f, "%.0f",
                                 "Sun & light shadow rays per pixel per frame (1-16). More = smoother soft shadows, cost ~linear.")) {
                        sky.shadow_samples = std::round(std::clamp(spp_f, 1.0f, 16.0f));
                    }
                    // Global illumination
                    rt_field(5302u, "GI Intensity", render_controls.rt_indirect, 0.01f, 0.0f, 5.0f, "%.2f", "Scale of ray-traced sky + bounce light.");
                    if (!pure) {
                        f32 rays_f = static_cast<f32>(render_controls.rt_gi_rays);
                        if (rt_field(5303u, "GI Rays / Pixel", rays_f, 0.03f, 1.0f, 4.0f, "%.0f", "GI rays per pixel per frame (1-4).")) {
                            render_controls.rt_gi_rays = static_cast<u32>(std::clamp(std::lround(rays_f), 1L, 4L));
                        }
                    }
                    rt_field(5304u, pure ? "GI Distance (min 48 m)" : "GI Distance (m)", render_controls.rt_gi_distance, 0.2f, 1.0f, 500.0f, "%.1f", "Metres a GI ray may travel before it reads the sky.");
                    rt_field(5305u, "AO Radius (m)", render_controls.rt_ao_radius, 0.01f, 0.05f, 10.0f, "%.2f", "Ambient-occlusion ray length in metres.");
                    if (!pure) uictx.toggle_row("RT Reflections", render_controls.rt_reflections, col_accent);
                    if (uictx.button_at(uictx.x, uictx.y, uictx.w, 24.0f * sc, pure ? "Reset Pure RT" : "Reset Hybrid RT", false, col_muted, theme.font_label)) {
                        sky.shadow_samples = pure ? 4.0f : 1.0f;
                        render_controls.rt_indirect = 1.0f;
                        render_controls.rt_gi_rays = 4u;
                        render_controls.rt_gi_distance = 16.0f;
                        render_controls.rt_ao_radius = 0.9f;
                        render_controls.rt_reflections = true;
                    }
                    uictx.y += 30.0f * sc;
                } else {
                    ui.text(uictx.x + 2.0f * sc, uictx.y,
                            renderer::ui_fit_label(ui, "Raster uses the shadow map and screen-space AO/GI (Lighting tab).",
                                                   theme.font_caption * sc, uictx.w - 4.0f * sc),
                            theme.font_caption * sc, theme.muted_text);
                    uictx.y += 22.0f * sc;
                }
            }

            // ---- 3. Debug Views (ray-traced signals) + lighting stress test
            if (uictx.collapsing_section("Debug Views", renderer::UiIcon::Grid, sec_rnd_debug_, col_accent)) {
                const RenderMode m = render_mode_of(render_controls);
                if (m == RenderMode::HybridRT || m == RenderMode::PureRT) {
                    const int dbg = uictx.segmented_row({"Lit", "Shadow", "AO", "GI", "Cache"}, static_cast<int>(render_controls.rt_debug_view), col_accent, 24.0f, theme.font_label);
                    if (dbg >= 0) render_controls.rt_debug_view = static_cast<u32>(dbg);
                } else {
                    ui.text(uictx.x + 2.0f * sc, uictx.y,
                            renderer::ui_fit_label(ui, "Signal views are available in Hybrid RT and Pure RT.",
                                                   theme.font_caption * sc, uictx.w - 4.0f * sc),
                            theme.font_caption * sc, theme.muted_text);
                    uictx.y += 20.0f * sc;
                }
                const std::string ml_btn = megalights_showcase_
                                               ? std::format("Megalights Active ({}) [F9]", mega_lights_.size())
                                               : "+ Spawn Megalights Showcase [F9]";
                if (uictx.button_at(uictx.x, uictx.y, uictx.w, 26.0f * sc, ml_btn, megalights_showcase_, col_accent, theme.font_label)) {
                    toggle_megalights_showcase(cam.position);
                }
                uictx.y += 32.0f * sc;
            }

            // ---- 4. Anti-Aliasing & Upscaling
            if (uictx.collapsing_section("Anti-Aliasing & Upscaling", renderer::UiIcon::Grid, sec_rnd_aa_, col_accent)) {
                const int aa_c = uictx.segmented_row({"OFF", "FXAA", "TAA", "TAA HQ"}, static_cast<int>(render_controls.anti_aliasing), col_accent, 25.0f, theme.font_label);
                if (aa_c >= 0) render_controls.anti_aliasing = static_cast<renderer::AntiAliasing>(aa_c);
                if (world.dlss_supported()) {
                    const bool dlss_on = render_controls.upscaler == renderer::Upscaler::DLSS;
                    int dl_idx = 0;
                    if (dlss_on) {
                        switch (render_controls.upscale_quality) {
                        case renderer::UpscaleQuality::Native:      dl_idx = 1; break;
                        case renderer::UpscaleQuality::Quality:     dl_idx = 2; break;
                        case renderer::UpscaleQuality::Balanced:    dl_idx = 3; break;
                        case renderer::UpscaleQuality::Performance: dl_idx = 4; break;
                        default: dl_idx = 2; break;
                        }
                    }
                    const int d_c = uictx.segmented_row({"No AI", "DLAA", "Quality", "Balanced", "Perf"}, dl_idx, col_green, 25.0f, theme.font_caption);
                    if (d_c == 0) render_controls.upscaler = renderer::Upscaler::Off;
                    else if (d_c > 0) {
                        render_controls.upscaler = renderer::Upscaler::DLSS;
                        const std::array<renderer::UpscaleQuality, 4> qs = {
                            renderer::UpscaleQuality::Native, renderer::UpscaleQuality::Quality,
                            renderer::UpscaleQuality::Balanced, renderer::UpscaleQuality::Performance
                        };
                        render_controls.upscale_quality = qs[static_cast<usize>(d_c - 1)];
                    }
                    if (dlss_on) {
                        ui.text(uictx.x + 2 * sc, uictx.y,
                                std::format("Active: {}x{} -> {}x{}", world.stats().render_width, world.stats().render_height,
                                            static_cast<u32>(sw), static_cast<u32>(sh)),
                                theme.font_label * sc, {0.52f, 0.92f, 0.14f, 1.0f});
                        uictx.y += 18.0f * sc;
                    }
                }
            }

            // ---- 5. Viewport Display
            if (uictx.collapsing_section("Viewport Display", renderer::UiIcon::Grid, sec_rnd_view_, col_accent)) {
                const int ly_c = uictx.segmented_row({"1x Full", "2x Split", "4x Quad", "Dual 3D"}, static_cast<int>(viewport_layout), col_accent, 25.0f, theme.font_label);
                if (ly_c >= 0) viewport_layout = static_cast<ViewportLayout>(ly_c);
                const int sh_c = uictx.segmented_row({"Lit PBR", "Wireframe", "Lit + Wire"}, static_cast<int>(viewport_shading), col_accent, 25.0f, theme.font_label);
                if (sh_c >= 0) {
                    set_left_shading_mode(sh_c == 0 ? 0u : (sh_c == 1 ? 2u : 1u));
                }
            }
            uictx.end_scroll();
        } else if (inspector_tab == InspectorTab::Physics) {
            uictx.begin_scroll(ix, scroll_top, iw, scroll_h, inspector_scroll_[4]);

            if (uictx.collapsing_section("Physics World", renderer::UiIcon::Physics, sec_sim_rigid_, col_green)) {
                const auto& st = rigid_world_.stats();
                const f32 bw2 = (uictx.w - 6.0f * sc) * 0.5f;
                const std::string stats_line = physics_sim_in_editor_ || !editor_mode
                    ? std::format("Bodies: {}  Awake: {}  Sleep: {}  Contacts: {} ({:.2f}ms)",
                                  st.total_bodies, st.awake_bodies, st.sleeping_bodies, st.active_contacts, st.last_step_ms)
                    : "Idle (Click SIMULATE or F5 Play to run 60Hz solver)";
                ui.rect_rounded(uictx.x, uictx.y, uictx.w, 22.0f * sc, 5.0f * sc, col_well, col_border, 1.0f * sc);
                ui.text(uictx.x + 8.0f * sc, uictx.text_y(uictx.y, 22.0f * sc, theme.font_caption * sc),
                        renderer::ui_fit_label(ui, stats_line, theme.font_caption * sc, uictx.w - 16.0f * sc),
                        theme.font_caption * sc, physics_sim_in_editor_ ? col_green : col_muted);
                uictx.y += 27.0f * sc;

                if (!physics_sim_in_editor_) {
                    if (uictx.button_at(uictx.x, uictx.y, uictx.w, 28 * sc, "Simulate Physics in Editor", false, col_green, theme.font_label)) {
                        start_editor_physics_sim();
                    }
                    uictx.y += 33.0f * sc;
                } else {
                    if (uictx.button_at(uictx.x, uictx.y, bw2, 28 * sc, "Bake Resting Pose", true, col_accent, theme.font_label)) {
                        stop_editor_physics_sim(world, true);
                    }
                    if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 28 * sc, "Stop & Reset", false, col_rose, theme.font_label)) {
                        stop_editor_physics_sim(world, false);
                    }
                    uictx.y += 33.0f * sc;
                }

                const Vec3 fwd_p = math::normalize(cam.target - cam.position);
                const f32 bw3p = (uictx.w - 8.0f * sc) / 3.0f;
                // 1-Click Collision Surface & Dynamic Rigid Body Spawners (works even in Empty Pitch-Black Levels!)
                if (uictx.button_at(uictx.x, uictx.y, bw3p, 26 * sc, "+ Surface", false, col_green, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_p.x, 0.0f, fwd_p.z} * 6.5f;
                    p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) + 0.02f : 0.0f;
                    spawn_collision_surface(world, p);
                }
                if (uictx.button_at(uictx.x + bw3p + 4.0f * sc, uictx.y, bw3p, 26 * sc, "+ Rigid Box", false, col_accent, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_p.x, 0.0f, fwd_p.z} * 6.0f;
                    p.y = ground_height_at(p.x, p.z) + 2.6f;
                    const int idx = spawn_editable_poly(world, "RigidBox", renderer::PolyMesh::make_box(0.85f, 0.85f, 0.85f), p, true);
                    if (idx >= 0) {
                        auto& rb = entities[static_cast<usize>(idx)];
                        rb.phys.body_type = physics::BodyType::Dynamic;
                        rb.phys.shape = physics::ShapeType::Box;
                        rb.phys.mass = 15.0f;
                        rb.phys.friction = 0.55f;
                        rb.phys.restitution = 0.15f;
                        physics_world_dirty_ = true;
                        select_single(idx);
                        toast("Spawned Dynamic Rigid Box (15 kg)");
                    }
                }
                if (uictx.button_at(uictx.x + (bw3p + 4.0f * sc) * 2.0f, uictx.y, bw3p, 26 * sc, "+ Rigid Ball", false, col_amber, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_p.x, 0.0f, fwd_p.z} * 6.0f;
                    p.y = ground_height_at(p.x, p.z) + 3.2f;
                    const int idx = spawn_editable_poly(world, "RigidSphere", renderer::PolyMesh::make_sphere(28, 16, 0.48f), p, true);
                    if (idx >= 0) {
                        auto& rb = entities[static_cast<usize>(idx)];
                        rb.phys.body_type = physics::BodyType::Dynamic;
                        rb.phys.shape = physics::ShapeType::Sphere;
                        rb.phys.mass = 12.0f;
                        rb.phys.friction = 0.45f;
                        rb.phys.restitution = 0.42f;
                        physics_world_dirty_ = true;
                        select_single(idx);
                        toast("Spawned Dynamic Rigid Sphere (12 kg)");
                    }
                }
                uictx.y += 30.0f * sc;

                if (uictx.button_at(uictx.x, uictx.y, bw2, 26 * sc, "+ Weight Demo", false, col_accent, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_p.x, 0.0f, fwd_p.z} * 6.5f;
                    spawn_physics_stack_demo(world, p);
                }
                if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 26 * sc, "Blast Impulse", false, col_amber, theme.font_label)) {
                    Vec3 blast_c = (selected >= 0 && selected < static_cast<int>(entities.size()))
                        ? entities[static_cast<usize>(selected)].world_center()
                        : (cam.position + Vec3{fwd_p.x, 0.0f, fwd_p.z} * 6.5f);
                    if (!physics_sim_in_editor_ && editor_mode) start_editor_physics_sim();
                    const u32 hit_n = rigid_world_.apply_explosion(blast_c, 14.0f, 1450.0f, 0.65f);
                    play_spatial_ping(blast_c, 0.72f);
                    toast(std::format("Radial Blast pushed {} dynamic rigid bodies", hit_n));
                }
                uictx.y += 30.0f * sc;
                if (uictx.button_at(uictx.x, uictx.y, bw2, 26 * sc, "Throw Steel 140kg", false, col_accent, theme.font_label)) {
                    launch_physics_ball(world, cam.position, fwd_p, true);
                }
                if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 26 * sc, "Throw Rubber 2kg", false, col_rose, theme.font_label)) {
                    launch_physics_ball(world, cam.position, fwd_p, false);
                }
                uictx.y += 30.0f * sc;
                if (uictx.button_at(uictx.x, uictx.y, bw2, 28 * sc, "+ Fracture Bldg", false, col_green, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_p.x, 0.0f, fwd_p.z} * 10.5f;
                    spawn_fracture_building_demo(world, p);
                }
                if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 28 * sc, "City Complex BVH", false, col_accent, theme.font_label)) {
                    enable_smart_city_complex_collision(world);
                }
                uictx.y += 33.0f * sc;

                // ---- LIVE GRAVITY SYSTEM (Pushes straight to Jolt SetGravity + wakes sleeping bodies!) ----
                if (uictx.toggle_row("Gravity System Active", world_gravity_enabled_, col_green)) {
                    apply_world_gravity(true);
                    toast(world_gravity_enabled_
                        ? std::format("Gravity ON ({:.2f} m/s2)", world_gravity_vec_.y)
                        : "Gravity OFF (Zero-G)");
                }
                auto set_grav_preset = [&](f32 gy, const char* nm) {
                    world_gravity_enabled_ = (std::abs(gy) > 1e-4f);
                    world_gravity_vec_ = {0.0f, gy, 0.0f};
                    apply_world_gravity(true);
                    toast(std::format("Gravity Preset: {} ({:.2f} m/s2)", nm, gy));
                };
                if (uictx.button_at(uictx.x, uictx.y, bw3p, 22 * sc, "Earth", world_gravity_enabled_ && std::abs(world_gravity_vec_.y + 9.81f) < 0.05f, col_green, theme.font_caption)) {
                    set_grav_preset(-9.81f, "Earth");
                }
                if (uictx.button_at(uictx.x + bw3p + 4.0f * sc, uictx.y, bw3p, 22 * sc, "Moon", world_gravity_enabled_ && std::abs(world_gravity_vec_.y + 1.62f) < 0.05f, col_accent, theme.font_caption)) {
                    set_grav_preset(-1.62f, "Moon");
                }
                if (uictx.button_at(uictx.x + (bw3p + 4.0f * sc) * 2.0f, uictx.y, bw3p, 22 * sc, "Mars", world_gravity_enabled_ && std::abs(world_gravity_vec_.y + 3.71f) < 0.05f, col_amber, theme.font_caption)) {
                    set_grav_preset(-3.71f, "Mars");
                }
                uictx.y += 25.0f * sc;
                if (uictx.button_at(uictx.x, uictx.y, bw3p, 22 * sc, "Zero-G", !world_gravity_enabled_ || std::abs(world_gravity_vec_.y) < 0.05f, col_accent, theme.font_caption)) {
                    set_grav_preset(0.0f, "Zero-G");
                }
                if (uictx.button_at(uictx.x + bw3p + 4.0f * sc, uictx.y, bw3p, 22 * sc, "Heavy 2G", world_gravity_enabled_ && std::abs(world_gravity_vec_.y + 19.62f) < 0.05f, col_rose, theme.font_caption)) {
                    set_grav_preset(-19.62f, "Heavy 2G");
                }
                if (uictx.button_at(uictx.x + (bw3p + 4.0f * sc) * 2.0f, uictx.y, bw3p, 22 * sc, "Invert +G", world_gravity_enabled_ && std::abs(world_gravity_vec_.y - 9.81f) < 0.05f, col_amber, theme.font_caption)) {
                    set_grav_preset(9.81f, "Invert +G");
                }
                uictx.y += 26.0f * sc;

                if (uictx.property_slider(5038, "Gravity Y", world_gravity_vec_.y, -30.0f, 20.0f, col_accent, "%.2f m/s2")) {
                    world_gravity_enabled_ = true;
                    apply_world_gravity(true);
                }
                if (uictx.property_slider(5039, "Gravity X", world_gravity_vec_.x, -20.0f, 20.0f, col_rose, "%.2f m/s2")) {
                    world_gravity_enabled_ = true;
                    apply_world_gravity(true);
                }
                if (uictx.property_slider(5040, "Gravity Z", world_gravity_vec_.z, -20.0f, 20.0f, col_green, "%.2f m/s2")) {
                    world_gravity_enabled_ = true;
                    apply_world_gravity(true);
                }
                uictx.toggle_row("Show Colliders & Contacts", show_collider_debug, col_accent);
            }

            if (uictx.collapsing_section("Destruction", renderer::UiIcon::Physics, sec_sim_fracture_, col_amber)) {
                if (uictx.button_at(uictx.x, uictx.y, uictx.w, 28.0f * sc,
                                    fracture_arena_active_ ? "Reload Fracture Arena (5 Bays)" : "Open Fracture Arena Level (5 Bays)",
                                    fracture_arena_active_, col_green, theme.font_label)) {
                    load_fracture_arena_level(world);
                }
                uictx.y += 33.0f * sc;

                const auto& fst = fracture_sys_.stats();
                const std::string f_line = std::format("Clusters: {}  Bonds: {}  Chips: {}  Dust: {}",
                    fst.clusters, fst.intact_bonds, houdini_active_chips_, houdini_active_dust_);
                ui.rect_rounded(uictx.x, uictx.y, uictx.w, 20.0f * sc, 4.0f * sc, col_well, col_border, 1.0f * sc);
                ui.text(uictx.x + 8.0f * sc, uictx.text_y(uictx.y, 20.0f * sc, theme.font_caption * sc),
                        renderer::ui_fit_label(ui, f_line, theme.font_caption * sc, uictx.w - 16.0f * sc), theme.font_caption * sc, col_amber);
                uictx.y += 24.0f * sc;

                if (uictx.button_at(uictx.x, uictx.y, uictx.w, 26.0f * sc, "+ Concrete Tower (4 Storeys)", false, col_amber, theme.font_label)) {
                    const Vec3 fwd_t = math::normalize(cam.target - cam.position);
                    Vec3 p = cam.position + Vec3{fwd_t.x, 0.0f, fwd_t.z} * 12.0f;
                    spawn_houdini_demolition_tower(world, p);
                }
                uictx.y += 30.0f * sc;

                // 5 Engineering Fracture Patterns: UNIFORM | CLUSTER | GLASS | BRICK | WOOD
                const f32 bw5 = (uictx.w - 12.0f * sc) / 5.0f;
                const char* pnames[5] = {"Unif", "Clust", "Glass", "Brick", "Wood"};
                const physics::FracturePattern ppats[5] = {
                    physics::FracturePattern::Uniform,
                    physics::FracturePattern::Clustered,
                    physics::FracturePattern::Radial,
                    physics::FracturePattern::Brick,
                    physics::FracturePattern::Splinter,
                };
                for (int pi = 0; pi < 5; ++pi) {
                    if (uictx.button_at(uictx.x + static_cast<f32>(pi) * (bw5 + 3.0f * sc), uictx.y, bw5, 22 * sc,
                                        pnames[pi], fracture_ui_pattern_ == ppats[pi], col_amber, theme.font_label)) {
                        fracture_ui_pattern_ = ppats[pi];
                    }
                }
                uictx.y += 26.0f * sc;

                uictx.property_slider(5080, "Voronoi Cells", fracture_ui_cells_, 16.0f, 160.0f, col_accent, "%.0f");
                uictx.property_slider(5081, "Blast Charge (TNT)", fracture_ui_tnt_kg_, 0.1f, 100.0f, col_accent, "%.1f kg");

                const Vec3 fwd_f = math::normalize(cam.target - cam.position);
                const f32 bw2f = (uictx.w - 6.0f * sc) * 0.5f;
                if (uictx.button_at(uictx.x, uictx.y, bw2f, 27 * sc, "+ Bake Wall", false, col_green, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_f.x, 0.0f, fwd_f.z} * 7.0f;
                    spawn_engineered_fracture_wall(world, p);
                }
                if (uictx.button_at(uictx.x + bw2f + 6.0f * sc, uictx.y, bw2f, 27 * sc, "Detonate (MPa)", false, col_rose, theme.font_label)) {
                    Vec3 c = !fracture_placed_.empty()
                        ? (fracture_placed_.back().position + Vec3{0.0f, 1.35f, 0.25f})
                        : (cam.position + Vec3{fwd_f.x, 0.0f, fwd_f.z} * 7.0f);
                    detonate_fracture_blast(world, c);
                }
                uictx.y += 32.0f * sc;
            }

            if (uictx.collapsing_section("Water", renderer::UiIcon::Physics, sec_sim_water_, col_accent)) {
                uictx.property_slider(5031, "Wave Height",   water_settings.wave_height, 0.0f, 1.8f, col_accent, "%.2f m");
                uictx.property_slider(5032, "Foam & Chop",   water_settings.foam,        0.0f, 1.0f, col_accent,  "%.2f");
                bool any_water_buoy = false;
                for (const auto& we : entities) {
                    if (we.kind == EntityKind::Water && we.water_buoyancy_enabled) { any_water_buoy = true; break; }
                }
                if (uictx.button_at(uictx.x, uictx.y, uictx.w, 26 * sc,
                                    any_water_buoy ? "Water Buoyancy Surface: ON" : "Water Buoyancy Surface: OFF",
                                    any_water_buoy, col_accent, theme.font_label)) {
                    const bool next = !any_water_buoy;
                    for (auto& we : entities) {
                        if (we.kind == EntityKind::Water) we.water_buoyancy_enabled = next;
                    }
                    toast(next ? "Water buoyancy on - objects with Float enabled ride the waves"
                               : "Water Buoyancy DISABLED on water surfaces");
                }
                uictx.y += 30.0f * sc;
                // WP1: GPU Spectral FFT Ocean + GPU Shallow Water + 6 WATER.md Presets!
                const f32 bw2w = (uictx.w - 6.0f * sc) * 0.5f;
                if (uictx.button_at(uictx.x, uictx.y, bw2w, 25 * sc,
                                    gpu_ocean_enabled_ ? "GPU FFT Ocean: ON" : "GPU FFT Ocean: OFF",
                                    gpu_ocean_enabled_, col_accent, theme.font_label)) {
                    gpu_ocean_enabled_ = !gpu_ocean_enabled_;
                    toast(gpu_ocean_enabled_ ? "GPU FFT ocean active (3 cascades, JONSWAP/TMA)"
                                             : "Switched back to Gerstner water");
                }
                if (uictx.button_at(uictx.x + bw2w + 6.0f * sc, uictx.y, bw2w, 25 * sc,
                                    gpu_swe_enabled_ ? "GPU SWE Coast: ON" : "GPU SWE Coast: OFF",
                                    gpu_swe_enabled_, col_green, theme.font_label)) {
                    gpu_swe_enabled_ = !gpu_swe_enabled_;
                    toast(gpu_swe_enabled_ ? "GPU shallow water active"
                                           : "GPU Shallow Water OFF");
                }
                uictx.y += 29.0f * sc;
                if (gpu_ocean_enabled_) {
                    const char* onames[6] = {"Calm", "MOD", "Storm", "Swell", "Lake", "BAY"};
                    const f32 bw6 = (uictx.w - 15.0f * sc) / 6.0f;
                    for (int oi = 0; oi < 6; ++oi) {
                        if (uictx.button_at(uictx.x + static_cast<f32>(oi) * (bw6 + 3.0f * sc), uictx.y, bw6, 21 * sc,
                                            onames[oi], ocean_preset_idx_ == oi, col_accent, theme.font_label)) {
                            ocean_preset_idx_ = oi;
                            auto& op = studio_ocean_params_;
                            op.resolution = 128u;
                            if (oi == 0)      { op.wind_speed = 5.0f;  op.fetch_km = 50.0f;   op.depth_m = 200.0f; op.swell = 0.2f; op.choppiness = 0.8f; op.patch_size = {250.0f, 37.0f, 5.3f}; }
                            else if (oi == 1) { op.wind_speed = 12.0f; op.fetch_km = 100.0f;  op.depth_m = 200.0f; op.swell = 0.0f; op.choppiness = 1.0f; op.patch_size = {250.0f, 37.0f, 5.3f}; }
                            else if (oi == 2) { op.wind_speed = 25.0f; op.fetch_km = 500.0f;  op.depth_m = 500.0f; op.swell = 0.0f; op.choppiness = 1.4f; op.patch_size = {1000.0f, 148.0f, 21.2f}; }
                            else if (oi == 3) { op.wind_speed = 8.0f;  op.fetch_km = 1000.0f; op.depth_m = 300.0f; op.swell = 0.9f; op.choppiness = 0.6f; op.patch_size = {800.0f, 118.4f, 17.0f}; }
                            else if (oi == 4) { op.wind_speed = 6.0f;  op.fetch_km = 5.0f;    op.depth_m = 20.0f;  op.swell = 0.0f; op.choppiness = 1.0f; op.patch_size = {250.0f, 37.0f, 5.3f}; }
                            else              { op.wind_speed = 10.0f; op.fetch_km = 30.0f;   op.depth_m = 4.0f;   op.swell = 0.0f; op.choppiness = 0.9f; op.patch_size = {250.0f, 37.0f, 5.3f}; }
                            toast(std::format("Ocean Preset -> {} (wind {:.0f} m/s, chop {:.1f})", onames[oi], op.wind_speed, op.choppiness));
                        }
                    }
                    uictx.y += 25.0f * sc;
                }
            }
            if (uictx.collapsing_section("Spawn Test Objects", renderer::UiIcon::Plus, sec_sim_spawn_, col_green)) {
                const Vec3 fwd_i = math::normalize(cam.target - cam.position);
                const f32 bw2 = (uictx.w - 6.0f * sc) * 0.5f;
                if (uictx.button_at(uictx.x, uictx.y, bw2, 28 * sc, "+ Water Surface", false, col_accent, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_i.x, 0, fwd_i.z} * 7.5f;
                    p.y = ground_height_at(p.x, p.z) + 0.06f;
                    spawn_water(world, p);
                }
                if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 28 * sc, "+ Verlet Cloth", false, col_rose, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_i.x, 0, fwd_i.z} * 4.8f;
                    p.y = ground_height_at(p.x, p.z) + 1.85f;
                    spawn_cloth(world, p);
                }
                uictx.y += 33.0f * sc;
                if (uictx.button_at(uictx.x, uictx.y, bw2, 28 * sc, "+ Destruct Wall", false, col_amber, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_i.x, 0, fwd_i.z} * 5.2f;
                    p.y = ground_height_at(p.x, p.z);
                    spawn_destructible_wall(world, p);
                }
                if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 28 * sc, "3D Audio Ping", false, col_green, theme.font_label)) {
                    play_spatial_ping(cam.position + Vec3{fwd_i.z * 3.0f, 0.0f, -fwd_i.x * 3.0f}, 1.2f);
                    toast("3D Spatial Audio Ping");
                }
                uictx.y += 33.0f * sc;
                if (uictx.button_at(uictx.x, uictx.y, bw2, 28 * sc, "+ Particle Emitter", false, {0.44f, 0.52f, 1.00f, 1.0f}, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_i.x, 0, fwd_i.z} * 4.8f;
                    p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) : 0.0f;
                    spawn_particle_emitter_pro(world, p);
                    sync_tab(InspectorTab::Object);
                }
                if (uictx.button_at(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 28 * sc, "+ Disintegration FX", false, {0.46f, 0.86f, 1.00f, 1.0f}, theme.font_label)) {
                    Vec3 p = cam.position + Vec3{fwd_i.x, 0, fwd_i.z} * 4.8f;
                    p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) : 0.0f;
                    spawn_disintegrator(world, p, "NOVA");
                    sync_tab(InspectorTab::Object);
                }
                uictx.y += 33.0f * sc;
            }
            uictx.end_scroll();
        } else if (sgb_active_ && (selected < 0 || selected >= static_cast<int>(entities.size()))) {
            uictx.begin_scroll(ix, scroll_top, iw, scroll_h, inspector_scroll_[0]);
            draw_sgb_inspector_panel(ui, world, uictx.x, uictx.y, uictx.w, sc,
                                     col_accent, col_green, col_amber, col_card, col_border, col_muted,
                                     btn, slider, theme);
            uictx.end_scroll();
        } else if (selected >= 0 && selected < static_cast<int>(entities.size())) {
            CraftEntity& ent = entities[static_cast<usize>(selected)];
            const u64 ent_guid = ensure_entity_guid(ent);

            // Full GPU-scissored scrollable Object Details Property Grid (NEVER cuts off bottom properties!)
            uictx.begin_scroll(ix, scroll_top, iw, scroll_h, inspector_scroll_[0]);
            const f32 ix_s = uictx.x;
            const f32 iw_s = uictx.w;
            f32& iy_s = uictx.y;

