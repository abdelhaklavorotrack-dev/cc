            // ---- 1. NOVA STUDIO 1.0 OBJECT IDENTITY HEADER (Icon + Editable Name + [v] Active + Tag/Layer + GUID)
            {
                const f32 oh = 36.0f * sc;
                const f32 ic_sz = 36.0f * sc;
                ui.rect_rounded(ix_s, iy_s, ic_sz, ic_sz, 8.0f * sc, theme.panel_header, col_border_hi, 1.0f * sc);
                const renderer::UiIcon e_ic =
                    ent.kind == EntityKind::PointLight ? renderer::UiIcon::Sun
                  : ent.kind == EntityKind::CineCamera ? renderer::UiIcon::Camera
                  : ent.kind == EntityKind::PlayerPawn ? renderer::UiIcon::Gamepad
                  : (ent.kind == EntityKind::Water || ent.kind == EntityKind::Cloth || ent.kind == EntityKind::RigidEmitter || ent.kind == EntityKind::Disintegrator) ? renderer::UiIcon::Physics
                                                                                      : renderer::UiIcon::Cube;
                ui.icon(e_ic, ix_s + ic_sz * 0.5f, iy_s + ic_sz * 0.5f, 20.0f * sc, col_text);

                // Active Checkbox (exact nova-studio.html blue #2f7bff checkbox!)
                const f32 act_w = 64.0f * sc;
                const f32 name_x = ix_s + ic_sz + 7.0f * sc;
                const f32 name_w = std::max(60.0f * sc, iw_s - ic_sz - act_w - 14.0f * sc);
                if (uictx.text_input_box(9302u, name_x, iy_s + 2.0f * sc, name_w, oh - 4.0f * sc, ent.name,
                                         "Object Name", input, focused_text_id, false, nullptr, ui_time_sec_)) {
                    scene_dirty = true;
                }
                if (uictx.hit_rect(name_x, iy_s, name_w, oh)) {
                    uictx.set_help("Entity.Name", "Editable scene display name shown in Scene Hierarchy and Inspector.");
                }

                const f32 cbx = name_x + name_w + 8.0f * sc;
                const f32 cby = iy_s + (oh - 17.0f * sc) * 0.5f;
                const bool hov_act = uictx.hit_rect(cbx - 2.0f * sc, iy_s, act_w, oh);
                if (hov_act) uictx.set_help("Entity.Active", "Toggles rendering, shadow casting, and ray-tracing visibility [H].");
                ui.rect_rounded(cbx, cby, 17.0f * sc, 17.0f * sc, 4.0f * sc,
                                ent.visible ? col_accent : col_well,
                                ent.visible ? col_accent : col_border_hi, 1.0f * sc);
                if (ent.visible) {
                    ui.line(cbx + 4.0f * sc, cby + 9.0f * sc, cbx + 7.2f * sc, cby + 12.2f * sc, 1.8f * sc, col_ink);
                    ui.line(cbx + 7.2f * sc, cby + 12.2f * sc, cbx + 13.0f * sc, cby + 5.0f * sc, 1.8f * sc, col_ink);
                }
                ui.text(cbx + 22.0f * sc, uictx.text_y(iy_s, oh, theme.font_label * sc), "Active", theme.font_label * sc, col_text);
                if (hov_act && lmb_press) toggle_entity_visible(selected, world);
                iy_s += oh + 8.0f * sc;

                // Tag & Layer 2-column selector row (Smart Tag Dropdown + Pipette Eyedropper + Layer Dropdown!)
                const f32 half_w = (iw_s - 6.0f * sc) * 0.5f;
                const f32 sel_h = 26.0f * sc;
                // Tag (free-text editable + Smart Tag Dropdown [v] + Eyedropper Suction Picker [Pipette]!)
                {
                    ui.text(ix_s, uictx.text_y(iy_s, sel_h, theme.font_label * sc), "Tag", theme.font_label * sc, col_muted);
                    const f32 sx = ix_s + 28.0f * sc, sw_t = half_w - 28.0f * sc;
                    const f32 cyc_w = 19.0f * sc;
                    const f32 pip_w = 21.0f * sc;
                    const f32 box_w = std::max(32.0f * sc, sw_t - cyc_w - pip_w - 4.0f * sc);
                    if (uictx.hit_rect(sx, iy_s, box_w, sel_h)) {
                        uictx.set_help("Entity.Tag", "Smart Tag (editable text or pick from Smart Tag dropdown menu).");
                    }
                    const std::string prev_tag = ent.tag;
                    (void)uictx.text_input_box(9421u, sx, iy_s, box_w, sel_h, ent.tag, "Tag...", input, focused_text_id,
                                               true, nullptr, ui_time_sec_);
                    const f32 cx_b = sx + box_w + 2.0f * sc;
                    const bool hov_c = uictx.hit_rect(cx_b, iy_s, cyc_w, sel_h);
                    if (hov_c) uictx.set_help("Entity.TagMenu", "Open Smart Tag dropdown menu (includes Smart Actor & all scene tags).");
                    ui.rect_rounded(cx_b, iy_s, cyc_w, sel_h, 5.0f * sc,
                                    show_tag_dropdown_ ? col_selected : col_well,
                                    (hov_c || show_tag_dropdown_) ? col_accent : col_border_hi, 1.0f * sc);
                    ui.icon(renderer::UiIcon::ChevronDown, cx_b + cyc_w * 0.5f, iy_s + sel_h * 0.5f, 9.0f * sc,
                            (hov_c || show_tag_dropdown_) ? col_text : col_muted);
                    if (hov_c && lmb_press) {
                        show_tag_dropdown_ = !show_tag_dropdown_;
                        show_layer_dropdown_ = false;
                        tag_dropdown_pos_ = {sx, iy_s + sel_h + 3.0f * sc};
                        tag_dropdown_w_ = std::max(188.0f * sc, sw_t + 36.0f * sc);
                        tag_dropdown_opened_this_frame_ = true;
                    }
                    // Eyedropper / Suction Picker icon button: click to copy Tag from any object in Viewport/Outliner!
                    const f32 px_b = cx_b + cyc_w + 2.0f * sc;
                    const bool pip_act = (eyedropper_mode_ == EyedropperMode::EntityTagCopy && eyedropper_owner_idx_ == selected);
                    const bool hov_p = uictx.hit_rect(px_b, iy_s, pip_w, sel_h);
                    if (hov_p) uictx.set_help("Entity.TagEyedropper", "Eyedropper: click any object in Viewport or Outliner to copy its Tag.");
                    const Vec4 pip_col{0.22f, 0.96f, 0.90f, 1.0f};
                    ui.rect_rounded(px_b, iy_s, pip_w, sel_h, 5.0f * sc,
                                    pip_act ? Vec4{0.10f, 0.34f, 0.36f, 0.95f} : col_well,
                                    (hov_p || pip_act) ? pip_col : col_border_hi, 1.0f * sc);
                    draw_eyedropper_icon(ui, px_b + pip_w * 0.5f, iy_s + sel_h * 0.5f, 12.5f * sc,
                                         (hov_p || pip_act) ? pip_col : col_muted);
                    if (hov_p && lmb_press) {
                        start_eyedropper(EyedropperMode::EntityTagCopy, selected,
                                         "Eyedropper ON: Click any object in Viewport or Outliner to copy its Tag!");
                    }
                    if (ent.tag != prev_tag) {
                        for (int mi : multi_selected_) {
                            if (mi >= 0 && mi < static_cast<int>(entities.size())) entities[static_cast<usize>(mi)].tag = ent.tag;
                        }
                        scene_dirty = true;
                    }
                }
                // Layer (with real clickable dropdown menu!)
                {
                    const f32 lx0 = ix_s + half_w + 6.0f * sc;
                    ui.text(lx0, uictx.text_y(iy_s, sel_h, theme.font_label * sc), "Layer", theme.font_label * sc, col_muted);
                    const f32 sx = lx0 + 36.0f * sc, sw_l = half_w - 36.0f * sc;
                    const bool hov = uictx.hit_rect(sx, iy_s, sw_l, sel_h);
                    if (hov) uictx.set_help("Entity.Layer", "Open Layer dropdown menu (Physics collision & visibility layer).");
                    ui.rect_rounded(sx, iy_s, sw_l, sel_h, 6.0f * sc,
                                    show_layer_dropdown_ ? col_selected : col_well,
                                    (hov || show_layer_dropdown_) ? col_accent : col_border_hi, 1.0f * sc);
                    ui.text(sx + 8.0f * sc, uictx.text_y(iy_s, sel_h, theme.font_label * sc), ent.layer, theme.font_label * sc, col_text);
                    ui.icon(renderer::UiIcon::ChevronDown, sx + sw_l - 10.0f * sc, iy_s + sel_h * 0.5f, 9.0f * sc,
                            (hov || show_layer_dropdown_) ? col_text : col_muted);
                    if (hov && lmb_press) {
                        show_layer_dropdown_ = !show_layer_dropdown_;
                        show_tag_dropdown_ = false;
                        layer_dropdown_pos_ = {sx, iy_s + sel_h + 3.0f * sc};
                        layer_dropdown_w_ = std::max(132.0f * sc, sw_l);
                        layer_dropdown_opened_this_frame_ = true;
                    }
                }
                iy_s += sel_h + 6.0f * sc;

                // FrostEd Annotations / GUID + Quick Actions Row (LOCK | FOCUS | DUP | DEL)
                const std::string guid_str = std::format("GUID  {:012X}", ent_guid);
                ui.rect_rounded(ix_s, iy_s, iw_s, 21.0f * sc, 5.0f * sc, col_well, col_border, 1.0f * sc);
                ui.text(ix_s + 8.0f * sc, uictx.text_y(iy_s, 21.0f * sc, theme.font_caption * sc), guid_str, theme.font_caption * sc, col_muted);
                const Vec3 wsz = ent.world_size();
                const std::string sz_lbl = std::format("{:.1f}x{:.1f}x{:.1f}m", wsz.x, wsz.y, wsz.z);
                const f32 sz_w = ui.measure_text(sz_lbl, theme.font_caption * sc);
                ui.text(ix_s + iw_s - sz_w - 8.0f * sc, uictx.text_y(iy_s, 21.0f * sc, theme.font_caption * sc), sz_lbl, theme.font_caption * sc, renderer::kNovaStudioTheme.accent_text);
                if (uictx.hit_rect(ix_s, iy_s, iw_s, 21.0f * sc)) {
                    uictx.set_help("Annotations.Guid", "Unique 64-bit persistent entity identifier + world bounding dimensions.");
                }
                iy_s += 25.0f * sc;

                // Parent line (step 3.4b): who this object follows, jump to it, or detach it.
                {
                    const int par_idx = ent.parent_guid ? find_entity_by_guid(ent.parent_guid) : -1;
                    int n_kids = 0;
                    if (ent.guid != 0u)
                        for (const auto& oe : entities) n_kids += (oe.parent_guid == ent.guid) ? 1 : 0;
                    const f32 ph = 21.0f * sc;
                    const f32 pb_w = 52.0f * sc;
                    const bool has_par = par_idx >= 0;
                    const f32 txt_w = iw_s - (has_par ? (pb_w + 4.0f * sc) * 2.0f : 0.0f);
                    ui.rect_rounded(ix_s, iy_s, txt_w, ph, 5.0f * sc, col_well, has_par ? col_green : col_border, 1.0f * sc);
                    std::string pl = has_par ? "Parent  " + entities[static_cast<usize>(par_idx)].name : std::string("Parent  (none)");
                    if (n_kids > 0) pl += std::format("   |  {} child{}", n_kids, n_kids == 1 ? "" : "ren");
                    ui.text(ix_s + 8.0f * sc, uictx.text_y(iy_s, ph, theme.font_caption * sc), pl, theme.font_caption * sc,
                            has_par ? col_text : col_muted);
                    if (uictx.hit_rect(ix_s, iy_s, txt_w, ph)) {
                        uictx.set_help("Entity.Parent", "Parent: drag this object onto another in Scene Hierarchy, or Ctrl+P. Alt+P / Clear detaches it.");
                    }
                    if (has_par) {
                        const f32 bx = ix_s + txt_w + 4.0f * sc;
                        if (uictx.button_at(bx, iy_s, pb_w, ph, "Select", false, col_accent, theme.font_caption, "Select the parent")) {
                            select_single(par_idx);
                            sync_tab(InspectorTab::Object);
                        } else if (uictx.button_at(bx + pb_w + 4.0f * sc, iy_s, pb_w, ph, "Clear", false, col_amber, theme.font_caption,
                                                   "Detach from the parent (keeps its place in the world) [Alt+P]")) {
                            if (set_entity_parent(selected, -1)) toast("Unparented " + ent.name);
                        }
                    }
                    iy_s += ph + 4.0f * sc;
                }

                const f32 qa_w = (iw_s - 10.0f * sc) / 3.0f;
                const f32 qa_h = 23.0f * sc;
                if (uictx.button_at(ix_s, iy_s, qa_w, qa_h, ent.locked ? "Locked" : "Lock", ent.locked, col_amber, theme.font_label, "Prevent accidental move/delete [L]")) {
                    ent.locked = !ent.locked;
                    toast((ent.locked ? "Locked: " : "Unlocked: ") + ent.name);
                }
                if (uictx.button_at(ix_s + qa_w + 5.0f * sc, iy_s, qa_w, qa_h, "Focus [F]", false, col_accent, theme.font_label, "Frame camera on this object [F]")) {
                    focus_entity(selected);
                }
                if (uictx.button_kind(ix_s + (qa_w + 5.0f * sc) * 2.0f, iy_s, qa_w, qa_h, "Delete", renderer::UiButtonKind::Danger, false, col_danger, theme.font_label, "Remove object from scene [Del]")) {
                    uictx.end_scroll();
                    delete_entity(selected, world);
                    return win_action;
                }
                iy_s += qa_h + 8.0f * sc;
            }

            // Contextual components: what this object actually is decides which sections exist at all.
            const bool mesh_like_sel = ent.kind == EntityKind::Mesh || ent.kind == EntityKind::Plane ||
                                       ent.kind == EntityKind::GridBox || ent.kind == EntityKind::Terrain ||
                                       ent.kind == EntityKind::DestructibleWall;
            const u64 sel_guid = ensure_entity_guid(ent);
            const bool has_script_comp = !ent.script_path.empty() || comp_script_guid_ == sel_guid;
            const bool has_physics_comp = mesh_like_sel || comp_physics_guid_ == sel_guid;
            const bool has_smart_comp = ent.smart->enabled || comp_smart_guid_ == sel_guid;

            // ---- 2. TRANSFORM SECTION (Exact nova-studio.html RGB X/Y/Z Numeric Fields - Click to type OR Drag to scrub!)
            if (true) { // filtered by collapsing_section("Transform")
                if (uictx.collapsing_section("Transform", renderer::UiIcon::Move, sec_obj_transform_, col_accent)) {
                    bool xform_changed = false;
                    bool scale_changed = false;
                    if (ent.locked) {
                        ui.rect_rounded(ix_s, iy_s, iw_s, 26.0f * sc, 6.0f * sc, {0.14f, 0.11f, 0.08f, 0.85f}, col_amber, 1.0f * sc);
                        ui.text(ix_s + 10.0f * sc, uictx.text_y(iy_s, 26.0f * sc, theme.font_label * sc), "Transform LOCKED - unlock above to edit", theme.font_label * sc, col_amber);
                        iy_s += 32.0f * sc;
                    } else {
                        const f32 lbl_w = 60.0f * sc;
                        const f32 rst_w = 22.0f * sc;
                        const f32 v3_x = ix_s + lbl_w;
                        const f32 v3_gap = 4.0f * sc;
                        const f32 v3_fw = (iw_s - lbl_w - rst_w - 4.0f * sc - v3_gap * 2.0f) / 3.0f;
                        const f32 fh = 26.0f * sc;

                        // Axis Lock [X] [Y] [Z]: only the lit axes can be changed below (one = axis, two = plane XY / XZ / YZ).
                        // Same global lock as the viewport gizmo and the X / Y / Z hotkeys.
                        {
                            const Vec4 axc[3] = {Vec4{0.96f, 0.30f, 0.32f, 1.0f}, Vec4{0.26f, 0.88f, 0.44f, 1.0f}, Vec4{0.30f, 0.62f, 1.00f, 1.0f}};
                            const char* axn[3] = {"X", "Y", "Z"};
                            const std::string lk_lbl = axis_lock_mask_ ? std::string("Lock: ") + axis_lock_label() : std::string("Axis Lock");
                            ui.text(ix_s + 2.0f * sc, uictx.text_y(iy_s, 21.0f * sc, theme.font_label * sc), lk_lbl, theme.font_label * sc,
                                    axis_lock_mask_ ? col_accent : col_muted);
                            const f32 cw = (v3_fw);
                            for (int ai = 0; ai < 3; ++ai) {
                                const int ib = kUiAxis[ai]; // UI X / Y / Z -> internal bit
                                const bool on_ = (axis_lock_mask_ >> ib) & 1;
                                if (uictx.button_at(v3_x + (cw + v3_gap) * static_cast<f32>(ai), iy_s, cw, 21.0f * sc, axn[ai], on_, axc[ai],
                                                    theme.font_label, "Axis lock for viewport drag (gizmo). Typed numbers always apply. Combine two for a plane. Hotkeys X / Y / Z")) {
                                    axis_lock_mask_ ^= static_cast<u8>(1u << ib);
                                    if ((axis_lock_mask_ & 7) == 7) axis_lock_mask_ = 0;
                                }
                            }
                            iy_s += 21.0f * sc + 5.0f * sc;
                        }

                        // Position [X] [Y] [Z] [Reset]
                        ui.text(ix_s + 2.0f * sc, uictx.text_y(iy_s, fh, theme.font_label * sc), "Position", theme.font_label * sc, col_muted);
                        {
                            const Vec3 prev_p = ent.position;
                            bool p_c = false;
                            p_c |= uictx.numeric_field(9401u, v3_x,                      iy_s, v3_fw, fh, "X", cx_col, ent.position.x, 0.04f, -1000.0f, 1000.0f, "%.2f", input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_, "Transform.Position.X", "World X coordinate in meters. Click to type exact value or drag horizontally to scrub.");
                            p_c |= uictx.numeric_field(9402u, v3_x + (v3_fw + v3_gap),   iy_s, v3_fw, fh, "Y", cy_col, ent.position.z, 0.04f, -1000.0f, 1000.0f, "%.2f", input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_, "Transform.Position.Y", "World elevation (Y) in meters. Click to type or drag horizontally.");
                            p_c |= uictx.numeric_field(9403u, v3_x + (v3_fw + v3_gap)*2, iy_s, v3_fw, fh, "Z", cz_col, ent.position.y, 0.04f, -200.0f,  1000.0f, "%.2f", input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_, "Transform.Position.Z", "World Z coordinate in meters. Click to type or drag horizontally.");
                            if (p_c) {
                                const Vec3 next_p = ent.position;
                                ent.position = prev_p;
                                push_undo_coalesced(9401u + ent.guid * 17u, "Position " + ent.name);
                                ent.position = next_p;
                                xform_changed = true;
                            }
                        }
                        if (uictx.icon_button(ix_s + iw_s - rst_w, iy_s, rst_w, fh, renderer::UiIcon::Reset, false, col_muted, "Snap Position to Origin / Ground")) {
                            push_undo("Reset Position " + ent.name);
                            ent.position = {0.0f, ground_height_at(0.0f, 0.0f), 0.0f};
                            xform_changed = true;
                        }
                        iy_s += fh + 5.0f * sc;

                        // Rotation [X] [Y] [Z] [Reset]
                        ui.text(ix_s + 2.0f * sc, uictx.text_y(iy_s, fh, theme.font_label * sc), "Rotation", theme.font_label * sc, col_muted);
                        {
                            const Vec3 prev_r = ent.rotation_deg;
                            bool r_c = false;
                            r_c |= uictx.numeric_field(9411u, v3_x,                      iy_s, v3_fw, fh, "X", cx_col, ent.rotation_deg.x, 0.45f, -360.0f, 360.0f, "%.1f", input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_, "Transform.Rotation.X", "Pitch angle in degrees around local X axis.");
                            r_c |= uictx.numeric_field(9412u, v3_x + (v3_fw + v3_gap),   iy_s, v3_fw, fh, "Y", cy_col, ent.rotation_deg.z, 0.45f, -360.0f, 360.0f, "%.1f", input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_, "Transform.Rotation.Y", "Yaw heading angle in degrees around world Y axis.");
                            r_c |= uictx.numeric_field(9413u, v3_x + (v3_fw + v3_gap)*2, iy_s, v3_fw, fh, "Z", cz_col, ent.rotation_deg.y, 0.45f, -360.0f, 360.0f, "%.1f", input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_, "Transform.Rotation.Z", "Roll angle in degrees around local Z axis.");
                            if (r_c) {
                                const Vec3 next_r = ent.rotation_deg;
                                ent.rotation_deg = prev_r;
                                push_undo_coalesced(9411u + ent.guid * 17u, "Rotate " + ent.name);
                                ent.rotation_deg = next_r;
                                xform_changed = true;
                            }
                        }
                        if (uictx.icon_button(ix_s + iw_s - rst_w, iy_s, rst_w, fh, renderer::UiIcon::Reset, false, col_muted, "Reset Rotation to (0, 0, 0)")) {
                            push_undo("Reset Rotation " + ent.name);
                            ent.rotation_deg = {0.0f, 0.0f, 0.0f};
                            xform_changed = true;
                        }
                        iy_s += fh + 5.0f * sc;

                        // Scale [X] [Y] [Z] [Reset]
                        if (ent.kind != EntityKind::PointLight) {
                            ui.text(ix_s + 2.0f * sc, uictx.text_y(iy_s, fh, theme.font_label * sc), "Scale", theme.font_label * sc, col_muted);
                            const Vec3 prev_s = ent.scale;
                            const bool sx_c = uictx.numeric_field(9421u, v3_x,                      iy_s, v3_fw, fh, "X", cx_col, ent.scale.x, 0.02f, 0.01f, 500.0f, "%.2f", input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_, "Transform.Scale.X", "X scale multiplier (linked proportionally when Uniform Link is ON).");
                            const bool sz_c = uictx.numeric_field(9422u, v3_x + (v3_fw + v3_gap),   iy_s, v3_fw, fh, "Y", cy_col, ent.scale.z, 0.02f, 0.01f, 500.0f, "%.2f", input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_, "Transform.Scale.Y", "Y scale multiplier.");
                            const bool sy_c = uictx.numeric_field(9423u, v3_x + (v3_fw + v3_gap)*2, iy_s, v3_fw, fh, "Z", cz_col, ent.scale.y, 0.02f, 0.01f, 500.0f, "%.2f", input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_, "Transform.Scale.Z", "Z scale multiplier.");
                            if (sx_c || sy_c || sz_c) {
                                if (ent.scale_uniform && (axis_lock_mask_ & 7) == 0) {   // axis lock = per-axis scale
                                    const f32 ratio = sx_c ? (ent.scale.x / std::max(prev_s.x, 1e-4f))
                                                    : sy_c ? (ent.scale.y / std::max(prev_s.y, 1e-4f))
                                                           : (ent.scale.z / std::max(prev_s.z, 1e-4f));
                                    ent.scale = {std::clamp(prev_s.x * ratio, 0.01f, 500.0f),
                                                 std::clamp(prev_s.y * ratio, 0.01f, 500.0f),
                                                 std::clamp(prev_s.z * ratio, 0.01f, 500.0f)};
                                }
                                const Vec3 next_s = ent.scale;
                                ent.scale = prev_s;
                                push_undo_coalesced(9421u + ent.guid * 17u, "Scale " + ent.name);
                                ent.scale = next_s;
                                xform_changed = true;
                                scale_changed = true;
                            }
                            if (uictx.icon_button(ix_s + iw_s - rst_w, iy_s, rst_w, fh, renderer::UiIcon::Reset, false, col_muted, "Reset Scale to (1, 1, 1)")) {
                                push_undo("Reset Scale " + ent.name);
                                ent.scale = {1.0f, 1.0f, 1.0f};
                                xform_changed = true;
                                scale_changed = true;
                            }
                            iy_s += fh + 6.0f * sc;

                            // Quick Scale & Ground Utilities: [Ground] [Link XYZ] [0.1x] [1x] [1:1]
                            const f32 u5 = (iw_s - 16.0f * sc) / 5.0f;
                            const f32 uh = 21.0f * sc;
                            if (uictx.button_at(ix_s,                   iy_s, u5, uh, "Ground", false, col_green, theme.font_label, "Drop object flush onto terrain/Collision Surface")) {
                                push_undo(); drop_entity_to_surface(selected, world); xform_changed = true;
                            }
                            if (uictx.button_at(ix_s + (u5 + 4*sc),     iy_s, u5, uh, ent.scale_uniform ? "Link" : "Free", ent.scale_uniform, col_accent, theme.font_label, "Lock uniform XYZ scaling")) {
                                ent.scale_uniform = !ent.scale_uniform;
                            }
                            if (uictx.button_at(ix_s + (u5 + 4*sc)*2,   iy_s, u5, uh, "0.5x", false, col_muted, theme.font_label)) { push_undo(); ent.scale = {0.5f, 0.5f, 0.5f}; xform_changed = true; scale_changed = true; }
                            if (uictx.button_at(ix_s + (u5 + 4*sc)*3,   iy_s, u5, uh, "1x",   false, col_accent, theme.font_label)) { push_undo(); ent.scale = {1.0f, 1.0f, 1.0f}; xform_changed = true; scale_changed = true; }
                            if (uictx.button_at(ix_s + (u5 + 4*sc)*4,   iy_s, u5, uh, "1:1",  false, col_green, theme.font_label, "Restore authentic real-world file meters")) {
                                const f32 ns = std::clamp(ent.native_scale_inv, 0.01f, 500.0f);
                                push_undo(); ent.scale = {ns, ns, ns}; xform_changed = true; scale_changed = true;
                            }
                            iy_s += uh + 6.0f * sc;
                        }
                    }
                    if (xform_changed) {
                        scene_dirty = true;
                        sync_group_transform(ent);
                        if (ent.has_collider) {
                            if (scale_changed) {
                                physics_scale_dirty_pending_ = true;
                                if (!lmb_down) {
                                    physics_scale_dirty_pending_ = false;
                                    physics_world_dirty_ = true;
                                }
                            } else {
                                rigid_world_.wake_all();
                            }
                        }
                        world.invalidate_contact_ao();
                        world.invalidate_shadows();
                    }
                }
            }

            // ---- 3. MESH RENDERER & ASSET PICKER CARDS (Exact nova-studio.html Asset Picker + Jump to Content Browser!)
            if (mesh_like_sel) { // filtered by collapsing_section("Mesh Renderer")
                if (uictx.collapsing_section("Mesh Renderer", renderer::UiIcon::Cube, sec_obj_mesh_, col_accent)) {
                    const f32 ah = 36.0f * sc;
                    const f32 lbl_w = 62.0f * sc;
                    const f32 brw_w = 28.0f * sc;
                    const f32 card_w = iw_s - lbl_w - brw_w - 6.0f * sc;

                    // Mesh Picker Card (Click -> Show in Content Browser | Double-Click -> Open 3D Asset Studio!)
                    {
                        const std::string mesh_lbl = !ent.source_path.empty()
                            ? std::filesystem::path(ent.source_path).filename().string()
                            : (ent.vgeo.valid() ? "VGEO_Mesh" : (ent.name + "_Mesh"));
                        auto jump_mesh_to_cb = [&]() {
                            content_browser_open = true; show_output_log = false; viewport_maximized = false;
                            cb_search_.clear();
                            cb_type_filter_mask_ = (1u << static_cast<u32>(nova::editor::AssetType::Model));
                            cb_navigate_to("", true);
                            cb_grid_scroll_ = 0.0f;
                            if (!ent.source_path.empty()) {
                                if (const auto s = asset_vfs_.snapshot()) {
                                    const std::string fn = std::filesystem::path(ent.source_path).filename().string();
                                    const std::string norm_src = nova::editor::AssetVfs::normalize_rel(std::filesystem::path(ent.source_path));
                                    for (const auto& ae : s->all_entries) {
                                        if (ae.type == nova::editor::AssetType::Model &&
                                            (ae.rel_path == norm_src || ae.name == fn)) {
                                            cb_selected_rel_ = ae.rel_path;
                                            break;
                                        }
                                    }
                                }
                            }
                            toast("Content Browser -> Located 3D Mesh: " + mesh_lbl);
                        };
                        ui.text(ix_s + 2.0f * sc, uictx.text_y(iy_s, ah, theme.font_label * sc), "Mesh", theme.font_label * sc, col_muted);
                        const bool hov_mesh_card = uictx.hit_rect(ix_s + lbl_w, iy_s, card_w, ah);
                        ui.rect_rounded(ix_s + lbl_w, iy_s, card_w, ah, 7.0f * sc,
                                        hov_mesh_card ? col_card_hi : col_well,
                                        hov_mesh_card ? col_accent : col_border_hi, 1.0f * sc);
                        ui.icon(renderer::UiIcon::Cube, ix_s + lbl_w + 16.0f * sc, iy_s + ah * 0.5f, 16.0f * sc, col_accent);
                        ui.text(ix_s + lbl_w + 30.0f * sc, uictx.text_y(iy_s, ah, theme.font_label * sc),
                                renderer::ui_fit_label(ui, mesh_lbl, theme.font_label * sc, card_w - 38.0f * sc), theme.font_label * sc, col_text);
                        if (hov_mesh_card) {
                            uictx.set_help("MeshRenderer.Mesh", "Click: Reveal 3D Model (.glb) in Content Browser | Double-Click: Open 3D Asset Studio");
                            if (lmb_dbl && !ent.source_path.empty()) {
                                if (const auto s = asset_vfs_.snapshot()) {
                                    const std::string fn = std::filesystem::path(ent.source_path).filename().string();
                                    for (const auto& ae : s->all_entries) {
                                        if (ae.type == nova::editor::AssetType::Model && ae.name == fn) {
                                            open_model_asset_studio(ae, true);
                                            break;
                                        }
                                    }
                                }
                            } else if (lmb_press) {
                                jump_mesh_to_cb();
                            }
                        }
                        if (uictx.icon_button(ix_s + iw_s - brw_w, iy_s + 4.0f * sc, brw_w, ah - 8.0f * sc,
                                              renderer::UiIcon::Folder, false, col_amber, "Show 3D Model in Content Browser")) {
                            jump_mesh_to_cb();
                        }
                        iy_s += ah + 6.0f * sc;
                    }

                    // Material Picker Card (Click -> Show in Content Browser | Double-Click -> Open Material Graph!)
                    {
                        std::string mat_lbl = "Default_PBR_Mat";
                        if (!ent.material_path.empty()) {
                            mat_lbl = std::filesystem::path(ent.material_path).stem().string();
                            if (mat_lbl.ends_with(".nova.mat")) mat_lbl.resize(mat_lbl.size() - 9);
                        } else {
                            for (const auto& mp : mat_palette_) {
                                if (mp.second.id == ent.material.id) { mat_lbl = mp.first + "_Mat"; break; }
                            }
                        }
                        auto jump_material_to_cb = [&]() {
                            content_browser_open = true; show_output_log = false; viewport_maximized = false;
                            cb_search_.clear();
                            cb_type_filter_mask_ = (1u << static_cast<u32>(nova::editor::AssetType::Material))
                                                 | (1u << static_cast<u32>(nova::editor::AssetType::Texture));
                            cb_navigate_to("", true);
                            cb_grid_scroll_ = 0.0f;
                            if (const auto s = asset_vfs_.snapshot()) {
                                if (!ent.material_path.empty()) {
                                    const std::string norm_m = nova::editor::AssetVfs::normalize_rel(std::filesystem::path(ent.material_path));
                                    for (const auto& ae : s->all_entries) {
                                        if (ae.rel_path == norm_m) {
                                            cb_selected_rel_ = ae.rel_path;
                                            break;
                                        }
                                    }
                                } else {
                                    std::string stem = !ent.source_path.empty()
                                        ? std::filesystem::path(ent.source_path).stem().string()
                                        : ent.name;
                                    for (char& ch : stem) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                                    for (const auto& ae : s->all_entries) {
                                        if (ae.type == nova::editor::AssetType::Material &&
                                            !stem.empty() && ae.name_lower.find(stem) != std::string::npos) {
                                            cb_selected_rel_ = ae.rel_path;
                                            break;
                                        }
                                    }
                                }
                            }
                            toast("Content Browser -> Located Material: " + mat_lbl);
                        };

                        ui.text(ix_s + 2.0f * sc, uictx.text_y(iy_s, ah, theme.font_label * sc), "Material", theme.font_label * sc, col_muted);
                        const bool hov_mat_card = uictx.hit_rect(ix_s + lbl_w, iy_s, card_w, ah);
                        ui.rect_rounded(ix_s + lbl_w, iy_s, card_w, ah, 7.0f * sc,
                                        hov_mat_card ? col_card_hi : col_well,
                                        hov_mat_card ? theme.domain_camera : col_border_hi, 1.0f * sc);
                        const f32 scx = ix_s + lbl_w + 17.0f * sc, scy = iy_s + ah * 0.5f;
                        ui.circle_filled(scx, scy, 10.5f * sc, Vec4{0.46f, 0.52f, 0.62f, 1.0f}, 18);
                        ui.circle_filled(scx - 3.0f * sc, scy - 3.0f * sc, 4.0f * sc, Vec4{0.92f, 0.95f, 1.0f, 0.78f}, 12);
                        ui.text(ix_s + lbl_w + 34.0f * sc, uictx.text_y(iy_s, ah, theme.font_label * sc),
                                renderer::ui_fit_label(ui, mat_lbl, theme.font_label * sc, card_w - 42.0f * sc), theme.font_label * sc, col_text);
                        if (hov_mat_card) {
                            uictx.set_help("MeshRenderer.Material", "Click: Show Materials in Content Browser | Double-Click: Open Visual PBR Material Graph");
                            if (lmb_dbl) {
                                open_material_graph_for_selected(&world);
                            } else if (lmb_press) {
                                jump_material_to_cb();
                            }
                        }
                        if (uictx.icon_button(ix_s + iw_s - brw_w, iy_s + 4.0f * sc, brw_w, ah - 8.0f * sc,
                                              renderer::UiIcon::Folder, false, col_amber, "Show Materials & Textures in Content Browser")) {
                            jump_material_to_cb();
                        }
                        iy_s += ah + 6.0f * sc;
                    }

                    if (uictx.toggle_row("Casts Shadows", ent.casts_shadow, col_accent)) {
                        scene_dirty = true;
                        world.invalidate_shadows();
                    }
                    if (uictx.toggle_row("Two-Sided Surface", ent.two_sided, col_accent)) {
                        scene_dirty = true;
                    }
                }
            }

            // Undo probe: Physics / Script / Smart Actor widgets write straight into `ent`. Snapshot their
            // fields here and, after the sections, turn any change into one coalesced undo step.
            const EntityGameplaySlice gameplay_undo_before = EntityGameplaySlice::capture(ent);
            const u64 gameplay_undo_serial = undo_push_serial_;
            const int gameplay_undo_idx = selected;

            // ---- 4. PHYSICS & COLLISION SECTION (Advanced Rigid Body + Smart Auto-Fit!)
            if (has_physics_comp) { // filtered by collapsing_section("Physics & Collision")
                if (uictx.collapsing_section("Physics & Collision", renderer::UiIcon::Physics, sec_obj_physics_, col_green)) {
                    if (uictx.toggle_row("Collider Active [C]", ent.has_collider, col_accent)) {
                        physics_world_dirty_ = true;
                        scene_dirty = true;
                    }
                    // Multi-Layer VGEO Collision Proxy & Sub-Body Controls (always visible for multi-layer meshes!)
                    if (ent.vgeo.valid() && ent.vgeo_layer_names.size() > 1u) {
                        const usize n_sl = std::min<usize>(ent.vgeo_layer_names.size(), 64u);
                        const u64 all_sl_bits = (n_sl >= 64u) ? ~0ull : ((1ull << n_sl) - 1ull);
                        const u64 auto_col_bits = detect_vgeo_collision_layer_mask(ent.vgeo_layer_names);
                        const f32 bw3m = (uictx.w - 8.0f * sc) / 3.0f;
                        const f32 bw2m = (uictx.w - 4.0f * sc) * 0.5f;
                        const Vec4 col_cyan{0.25f, 0.82f, 0.96f, 1.0f};

                        // Row 1: Collision Layer Source Presets
                        const bool is_all_col = ent.has_collider && (ent.vgeo_collision_mask == ~0ull || (ent.vgeo_collision_mask & all_sl_bits) == all_sl_bits);
                        const bool is_vis_col = ent.has_collider && (!is_all_col && (ent.vgeo_collision_mask & all_sl_bits) == (ent.vgeo_slice_mask & all_sl_bits));
                        const bool is_prx_col = ent.has_collider && (auto_col_bits != 0ull && (ent.vgeo_collision_mask & all_sl_bits) == auto_col_bits);
                        if (uictx.button_at(uictx.x, uictx.y, bw3m, 22 * sc, "All Layers", is_all_col, col_cyan, theme.font_caption)) {
                            push_undo();
                            ent.vgeo_collision_mask = ~0ull;
                            ent.has_collider = true;
                            ent.use_complex_collision = true;
                            rigid_world_renderer_ = &world;
                            physics_world_dirty_ = true; scene_dirty = true;
                            toast("Collision: ALL layers active");
                        }
                        if (uictx.button_at(uictx.x + bw3m + 4 * sc, uictx.y, bw3m, 22 * sc, "Visible Only", is_vis_col, col_cyan, theme.font_caption)) {
                            push_undo();
                            ent.vgeo_collision_mask = ent.vgeo_slice_mask & all_sl_bits;
                            ent.has_collider = true;
                            ent.use_complex_collision = true;
                            rigid_world_renderer_ = &world;
                            physics_world_dirty_ = true; scene_dirty = true;
                            toast("Collision synced to visible layers only");
                        }
                        if (auto_col_bits != 0ull) {
                            if (uictx.button_at(uictx.x + (bw3m + 4 * sc) * 2, uictx.y, bw3m, 22 * sc, "Proxy Only", is_prx_col, col_green, theme.font_caption)) {
                                push_undo();
                                ent.vgeo_slice_mask &= ~auto_col_bits;
                                ent.vgeo_collision_mask = auto_col_bits;
                                ent.has_collider = true;
                                ent.use_complex_collision = true;
                                rigid_world_renderer_ = &world;
                                physics_world_dirty_ = true; scene_dirty = true;
                                world.invalidate_contact_ao();
                                world.invalidate_shadows();
                                toast("Collision Proxy enabled (M_Collision hidden visually, active in Physics!)");
                            }
                        } else {
                            if (uictx.button_at(uictx.x + (bw3m + 4 * sc) * 2, uictx.y, bw3m, 22 * sc, "No Layers", ent.vgeo_collision_mask == 0ull, col_danger, theme.font_caption)) {
                                push_undo();
                                ent.vgeo_collision_mask = 0ull;
                                physics_world_dirty_ = true; scene_dirty = true;
                                toast("Disabled collision on all mesh layers");
                            }
                        }
                        uictx.y += 26.0f * sc;

                        // Editor-only Preview Invisible Collision Proxies toggle
                        if (uictx.toggle_row("Preview Hidden Colliders", show_vgeo_col_proxies_, col_cyan)) {
                            world.invalidate_contact_ao();
                        }

                        // Selected Layer Sub-Body Control Card (click any layer in Scene Hierarchy!)
                        if (selected_vgeo_slice_ >= 0 && static_cast<usize>(selected_vgeo_slice_) < n_sl) {
                            const u32 si = static_cast<u32>(selected_vgeo_slice_);
                            const u64 sbit = (1ull << si);
                            const bool s_vis = ((ent.vgeo_slice_mask & sbit) != 0ull);
                            const bool s_col = ((ent.vgeo_collision_mask & sbit) != 0ull);
                            const Vec3 lc = si < ent.vgeo_layer_colors.size() ? ent.vgeo_layer_colors[si] : Vec3{0.7f, 0.7f, 0.8f};
                            const u32 sl_ptris = world.vgeo_slice_collision_tris(ent.vgeo, si);

                            ui.rect_rounded(uictx.x, uictx.y, uictx.w, 22.0f * sc, 4.0f * sc, theme.panel_header, col_cyan, 1.0f * sc);
                            ui.rect_rounded(uictx.x + 6 * sc, uictx.y + 5 * sc, 10 * sc, 12 * sc, 2.5f * sc, {lc.x, lc.y, lc.z, 1.0f});
                            const std::string sl_hdr = std::format("Layer: {} ({} col tris)",
                                strip_layer_tri_suffix(ent.vgeo_layer_names[si]), sl_ptris);
                            ui.text(uictx.x + 21 * sc, uictx.text_y(uictx.y, 22.0f * sc, theme.font_caption * sc),
                                    renderer::ui_fit_label(ui, sl_hdr, theme.font_caption * sc, uictx.w - 28 * sc),
                                    theme.font_caption * sc, col_text);
                            uictx.y += 25.0f * sc;

                            // Role presets for selected layer: Visual+Solid | Visual Only | Collider Proxy | Disabled
                            if (uictx.button_at(uictx.x, uictx.y, bw2m, 21 * sc, "Visual + Solid", s_vis && s_col, col_green, theme.font_caption)) {
                                push_undo();
                                ent.vgeo_slice_mask |= sbit; ent.vgeo_collision_mask |= sbit;
                                ent.has_collider = true; ent.use_complex_collision = true;
                                rigid_world_renderer_ = &world; physics_world_dirty_ = true; scene_dirty = true;
                                world.invalidate_contact_ao(); world.invalidate_shadows();
                            }
                            if (uictx.button_at(uictx.x + bw2m + 4 * sc, uictx.y, bw2m, 21 * sc, "Visual Only", s_vis && !s_col, col_accent, theme.font_caption)) {
                                push_undo();
                                ent.vgeo_slice_mask |= sbit; ent.vgeo_collision_mask &= ~sbit;
                                rigid_world_renderer_ = &world; physics_world_dirty_ = true; scene_dirty = true;
                                world.invalidate_contact_ao(); world.invalidate_shadows();
                            }
                            uictx.y += 24.0f * sc;
                            if (uictx.button_at(uictx.x, uictx.y, bw2m, 21 * sc, "Collider Proxy", !s_vis && s_col, col_cyan, theme.font_caption)) {
                                push_undo();
                                ent.vgeo_slice_mask &= ~sbit; ent.vgeo_collision_mask |= sbit;
                                ent.has_collider = true; ent.use_complex_collision = true;
                                rigid_world_renderer_ = &world; physics_world_dirty_ = true; scene_dirty = true;
                                world.invalidate_contact_ao(); world.invalidate_shadows();
                            }
                            if (uictx.button_at(uictx.x + bw2m + 4 * sc, uictx.y, bw2m, 21 * sc, "Disabled", !s_vis && !s_col, col_danger, theme.font_caption)) {
                                push_undo();
                                ent.vgeo_slice_mask &= ~sbit; ent.vgeo_collision_mask &= ~sbit;
                                rigid_world_renderer_ = &world; physics_world_dirty_ = true; scene_dirty = true;
                                world.invalidate_contact_ao(); world.invalidate_shadows();
                            }
                            uictx.y += 25.0f * sc;

                            // Multi-Body Detach actions for the selected layer
                            if (uictx.button_at(uictx.x, uictx.y, bw2m, 22 * sc, "Detach Static Body", false, col_amber, theme.font_caption)) {
                                pending_vgeo_detach_ent_ = selected;
                                pending_vgeo_detach_slice_ = static_cast<i32>(si);
                                pending_vgeo_detach_dynamic_ = false;
                            }
                            if (uictx.button_at(uictx.x + bw2m + 4 * sc, uictx.y, bw2m, 22 * sc, "Detach Dynamic", false, col_amber, theme.font_caption)) {
                                pending_vgeo_detach_ent_ = selected;
                                pending_vgeo_detach_slice_ = static_cast<i32>(si);
                                pending_vgeo_detach_dynamic_ = true;
                            }
                            uictx.y += 26.0f * sc;
                        }

                        // Full-mesh Split into separate bodies button
                        if (uictx.button_at(uictx.x, uictx.y, uictx.w, 22 * sc,
                                            std::format("Split {} Layers -> Separate Bodies", n_sl),
                                            false, col_amber, theme.font_caption)) {
                            pending_vgeo_detach_ent_ = selected;
                            pending_vgeo_detach_slice_ = -2;
                            pending_vgeo_detach_dynamic_ = false;
                        }
                        uictx.y += 26.0f * sc;
                    }
                    if (ent.has_collider) {
                        bool float_ui = ent.float_on_water;
                        if (uictx.toggle_row("Float on Water (Buoyancy)", float_ui, col_accent)) {
                            ent.float_on_water = !ent.float_on_water;
                            if (ent.float_on_water) {
                                ent.has_collider = true;
                                ent.use_complex_collision = false;
                                ent.phys.body_type = physics::BodyType::Dynamic;
                                const f32 vol = std::max(0.001f,
                                    (ent.half_extents.x * 2.0f * std::abs(ent.scale.x)) *
                                    (ent.half_extents.y * 2.0f * std::abs(ent.scale.y)) *
                                    (ent.half_extents.z * 2.0f * std::abs(ent.scale.z)));
                                ent.phys.mass = std::clamp(vol * ent.buoyancy_density, 0.25f, 5000.0f);
                                toast(std::format("{} floats on water (density {:.0f} kg/m3 -> {:.2f} kg)",
                                                  ent.name, ent.buoyancy_density, ent.phys.mass));
                            }
                            physics_world_dirty_ = true;
                            scene_dirty = true;
                        }
                        uictx.y += 31.0f * sc;
                        if (ent.float_on_water) {
                            const f32 prev_d = ent.buoyancy_density;
                            uictx.property_slider(5156, "Density (<1000 Floats)", ent.buoyancy_density, 120.0f, 1800.0f, col_accent, "%.0f kg/m3");
                            if (std::abs(ent.buoyancy_density - prev_d) > 0.5f) {
                                const f32 vol = std::max(0.001f,
                                    (ent.half_extents.x * 2.0f * std::abs(ent.scale.x)) *
                                    (ent.half_extents.y * 2.0f * std::abs(ent.scale.y)) *
                                    (ent.half_extents.z * 2.0f * std::abs(ent.scale.z)));
                                ent.phys.mass = std::clamp(vol * ent.buoyancy_density, 0.25f, 5000.0f);
                                physics_world_dirty_ = true;
                                scene_dirty = true;
                            }
                        }
                        if (uictx.toggle_row("Use Complex Collision (BVH)", ent.use_complex_collision, col_accent)) {
                            if (ent.use_complex_collision && ent.phys.body_type == physics::BodyType::Dynamic) {
                                ent.phys.body_type = physics::BodyType::Static;
                                toast("Complex collision uses the shared static BVH - body switched to Static");
                            }
                            rigid_world_renderer_ = &world;
                            physics_world_dirty_ = true;
                            scene_dirty = true;
                        }
                        if (ent.use_complex_collision || (ent.vgeo.valid() && ent.vgeo_collision_mask != ~0ull)) {
                            u32 p_tris = 0u, s_tris = 0u;
                            u32 active_col_layers = 0u;
                            const usize n_sl = ent.vgeo.valid() ? std::min<usize>(ent.vgeo_layer_names.size(), 64u) : 0u;
                            if (ent.vgeo.valid() && n_sl > 1u && ent.vgeo_collision_mask != ~0ull) {
                                for (usize si = 0; si < n_sl; ++si) {
                                    if (((ent.vgeo_collision_mask >> si) & 1ull) == 0ull) continue;
                                    ++active_col_layers;
                                    p_tris += world.vgeo_slice_collision_tris(ent.vgeo, static_cast<u32>(si));
                                    s_tris += world.vgeo_slice_source_tris(ent.vgeo, static_cast<u32>(si));
                                }
                            } else {
                                const auto* cp = ent.vgeo.valid() ? world.vgeo_collision_proxy(ent.vgeo)
                                                                  : world.mesh_collision_proxy(ent.mesh);
                                p_tris = cp ? static_cast<u32>(cp->indices.size() / 3u) : 0u;
                                s_tris = cp ? cp->source_triangles : 0u;
                                active_col_layers = static_cast<u32>(n_sl);
                            }
                            const std::string c_badge = (p_tris > 0u)
                                ? (n_sl > 1u && ent.vgeo_collision_mask != ~0ull
                                    ? std::format("BVH Layers ({}/{}): {} tris (from {})", active_col_layers, n_sl, p_tris, s_tris)
                                    : (p_tris < s_tris
                                        ? std::format("BVH Proxy: {} tris (Auto-LOD from {}, Shared)", p_tris, s_tris)
                                        : std::format("BVH Exact: {} tris (Shared Instanced)", p_tris)))
                                : (ent.vgeo.valid() && ent.vgeo_collision_mask == 0ull
                                    ? "BVH Layers: 0 active (pass-through)"
                                    : "BVH Proxy: Ready on next Play/Sim");
                            ui.rect_rounded(uictx.x, uictx.y, uictx.w, 20.0f * sc, 4.0f * sc, col_well, col_accent, 1.0f * sc);
                            ui.text(uictx.x + 8.0f * sc, uictx.text_y(uictx.y, 20.0f * sc, theme.font_caption * sc),
                                    renderer::ui_fit_label(ui, c_badge, theme.font_caption * sc, uictx.w - 16.0f * sc),
                                    theme.font_caption * sc, col_accent);
                            uictx.y += 24.0f * sc;
                        }
                        const f32 bw3 = (uictx.w - 8.0f * sc) / 3.0f;
                        const f32 bw2 = (uictx.w - 6.0f * sc) * 0.5f;

                        // Body Type Selector: STATIC | DYNAMIC | KINEMATIC
                        if (uictx.button_at(uictx.x, uictx.y, bw3, 24 * sc, "Static",
                                            ent.phys.body_type == physics::BodyType::Static, col_accent, theme.font_label)) {
                            ent.phys.body_type = physics::BodyType::Static;
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        if (uictx.button_at(uictx.x + bw3 + 4 * sc, uictx.y, bw3, 24 * sc, "Dynamic",
                                            ent.phys.body_type == physics::BodyType::Dynamic, col_green, theme.font_label)) {
                            ent.phys.body_type = physics::BodyType::Dynamic;
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        if (uictx.button_at(uictx.x + (bw3 + 4 * sc) * 2, uictx.y, bw3, 24 * sc, "Kinematic",
                                            ent.phys.body_type == physics::BodyType::Kinematic, col_amber, theme.font_label)) {
                            ent.phys.body_type = physics::BodyType::Kinematic;
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        uictx.y += 28.0f * sc;

                        // Shape Selector: BOX | SPHERE | CAPSULE
                        if (uictx.button_at(uictx.x, uictx.y, bw3, 24 * sc, "Box",
                                            ent.phys.shape == physics::ShapeType::Box, col_accent, theme.font_label)) {
                            ent.phys.shape = physics::ShapeType::Box;
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        if (uictx.button_at(uictx.x + bw3 + 4 * sc, uictx.y, bw3, 24 * sc, "Sphere",
                                            ent.phys.shape == physics::ShapeType::Sphere, col_accent, theme.font_label)) {
                            ent.phys.shape = physics::ShapeType::Sphere;
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        if (uictx.button_at(uictx.x + (bw3 + 4 * sc) * 2, uictx.y, bw3, 24 * sc, "Capsule",
                                            ent.phys.shape == physics::ShapeType::Capsule, col_accent, theme.font_label)) {
                            ent.phys.shape = physics::ShapeType::Capsule;
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        uictx.y += 28.0f * sc;

                        // Smart Auto-Fit + Physical Material Preset Cycle!
                        if (uictx.button_at(uictx.x, uictx.y, bw2, 26 * sc, "Smart Auto-fit", false, col_green, theme.font_label)) {
                            smart_auto_fit_entity_collider(ent);
                        }
                        const std::string mat_lbl = std::format("Mat: {}", physics::material_preset_name(ent.phys.material));
                        if (uictx.button_at(uictx.x + bw2 + 6 * sc, uictx.y, bw2, 26 * sc, mat_lbl.c_str(), false, col_amber, theme.font_label)) {
                            const u8 next_p = static_cast<u8>((static_cast<u8>(ent.phys.material) % 8u) + 1u);
                            ent.phys.material = static_cast<physics::PhysicsMaterialPreset>(next_p);
                            const auto pm = physics::material_from_preset(ent.phys.material);
                            ent.phys.friction = pm.dynamic_friction;
                            ent.phys.restitution = pm.restitution;
                            ent.phys.mass = 0.0f; // Recompute auto-mass from new density
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        uictx.y += 31.0f * sc;

                        if (ent.phys.body_type == physics::BodyType::Dynamic) {
                            // Live Weight, Velocity & Sleep Telemetry Bar
                            const auto* rb_live = (ent.phys.body_id != physics::kInvalidBody)
                                ? rigid_world_.get_body(ent.phys.body_id) : nullptr;
                            const auto tmp_shape = build_entity_collision_shape(ent);
                            const auto tmp_mat = physics::material_from_preset(ent.phys.material);
                            const f32 eff_mass = rb_live ? rb_live->mass
                                : (ent.phys.mass > 0.0f ? ent.phys.mass : std::clamp(tmp_shape.compute_volume() * tmp_mat.density, 0.05f, 50000.0f));
                            const f32 cur_spd = rb_live ? math::length(rb_live->linear_velocity) : 0.0f;
                            const char* st_lbl = !rb_live ? "Ready" : (rb_live->is_sleeping ? "Sleep" : "Awake");
                            const std::string live_line = std::format("Weight: {:.1f} kg | Speed: {:.1f} m/s | {}", eff_mass, cur_spd, st_lbl);
                            ui.rect_rounded(uictx.x, uictx.y, uictx.w, 20.0f * sc, 4.0f * sc, col_well, col_border, 1.0f * sc);
                            ui.text(uictx.x + 8.0f * sc, uictx.text_y(uictx.y, 20.0f * sc, theme.font_caption * sc),
                                    live_line, theme.font_caption * sc, (rb_live && !rb_live->is_sleeping) ? col_green : col_accent);
                            uictx.y += 24.0f * sc;

                            if (uictx.property_slider(5070, "Mass (0=Auto)", ent.phys.mass, 0.0f, 500.0f, col_accent, "%.1f kg")) {
                                physics_world_dirty_ = true; scene_dirty = true;
                            }
                            if (uictx.button_at(uictx.x, uictx.y, bw3, 21 * sc, "LIGHT 5kg", false, col_green, theme.font_label)) {
                                ent.phys.mass = 5.0f; physics_world_dirty_ = true; scene_dirty = true;
                            }
                            if (uictx.button_at(uictx.x + bw3 + 4 * sc, uictx.y, bw3, 21 * sc, "MED 25kg", false, col_amber, theme.font_label)) {
                                ent.phys.mass = 25.0f; physics_world_dirty_ = true; scene_dirty = true;
                            }
                            if (uictx.button_at(uictx.x + (bw3 + 4 * sc) * 2, uictx.y, bw3, 21 * sc, "HEAVY 180kg", false, col_rose, theme.font_label)) {
                                ent.phys.mass = 180.0f; physics_world_dirty_ = true; scene_dirty = true;
                            }
                            uictx.y += 25.0f * sc;
                            if (uictx.property_slider(5071, "Gravity Scale", ent.phys.gravity_scale, 0.0f, 3.0f, col_accent, "%.2fx")) {
                                physics_world_dirty_ = true; scene_dirty = true;
                            }
                        }
                        if (uictx.property_slider(5072, "Friction", ent.phys.friction, 0.0f, 1.0f, col_accent, "%.2f")) {
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        if (uictx.property_slider(5073, "Bounciness", ent.phys.restitution, 0.0f, 0.98f, col_accent, "%.2f")) {
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        if (uictx.toggle_row("Trigger Volume", ent.phys.is_trigger, col_accent)) {
                            physics_world_dirty_ = true; scene_dirty = true;
                        }
                        if (ent.phys.body_type == physics::BodyType::Dynamic) {
                            if (uictx.toggle_row("Auto-CCD (Anti-Tunnel)", ent.phys.ccd, col_accent)) {
                                physics_world_dirty_ = true; scene_dirty = true;
                            }
                            if (uictx.toggle_row("Lock Upright (XZ)", ent.phys.lock_rot_xz, col_accent)) {
                                physics_world_dirty_ = true; scene_dirty = true;
                            }
                        }

                        // Developer Quick Actions: Drop to Surface + Test Impulse + Live Gravity Sim!
                        if (uictx.button_at(uictx.x, uictx.y, bw2, 24 * sc, "Drop to Surface", false, col_accent, theme.font_label)) {
                            drop_entity_to_surface(selected, world);
                        }
                        if (uictx.button_at(uictx.x + bw2 + 6 * sc, uictx.y, bw2, 24 * sc, "Impulse Up", false, col_green, theme.font_label)) {
                            ent.phys.body_type = physics::BodyType::Dynamic;
                            if (!physics_sim_in_editor_ && editor_mode) start_editor_physics_sim();
                            else if (physics_world_dirty_) rebuild_rigid_body_world();
                            if (ent.phys.body_id != physics::kInvalidBody) {
                                const auto* b = rigid_world_.get_body(ent.phys.body_id);
                                const f32 m = b ? std::max(b->mass, 1.0f) : 10.0f;
                                rigid_world_.apply_impulse(ent.phys.body_id, {0.0f, m * 6.5f, 0.0f});
                            }
                        }
                        uictx.y += 28.0f * sc;
                        if (!physics_sim_in_editor_) {
                            if (uictx.button_at(uictx.x, uictx.y, uictx.w, 25 * sc, "Simulate Gravity & Collisions", false, col_green, theme.font_label)) {
                                start_editor_physics_sim();
                            }
                        } else {
                            if (uictx.button_at(uictx.x, uictx.y, bw2, 25 * sc, "Bake Pose", true, col_accent, theme.font_label)) {
                                stop_editor_physics_sim(world, true);
                            }
                            if (uictx.button_at(uictx.x + bw2 + 6 * sc, uictx.y, bw2, 25 * sc, "Stop & Reset", false, col_rose, theme.font_label)) {
                                stop_editor_physics_sim(world, false);
                            }
                        }
                        uictx.y += 29.0f * sc;
                    }
                    if (uictx.toggle_row("Hidden Acts Solid", render_controls.collide_when_hidden, col_accent)) {
                        toast(render_controls.collide_when_hidden ? "Hidden objects act as solid barriers" : "Hidden objects are pass-through");
                    }
                }
            }

            // ---- 5. AI-FIRST LUA 5.4 SCRIPTING COMPONENT (Zero-Compile Instant Hot-Reload!)
            if (has_script_comp) { // filtered by collapsing_section("Script (Lua)")
                const Vec4 col_lua = theme.domain_script;
                if (uictx.collapsing_section("Script (Lua)", renderer::UiIcon::Script, sec_obj_script_, col_lua)) {
                    const u64 uid = ensure_entity_guid(ent);
                    const auto sst = script_engine_.status_of(uid);

                    if (!ent.script_path.empty()) {
                        // Attached script card + live status dot
                        const f32 sy = uictx.y;
                        const f32 scard_h = 26.0f * sc;
                        const Vec4 st_col = sst.has_error ? col_danger
                                          : (ent.script_enabled && (!editor_mode || ent.script_run_in_editor) ? col_green : col_amber);
                        ui.rect_rounded(uictx.x, sy, uictx.w, scard_h, 6.0f * sc, col_well,
                                        sst.has_error ? col_danger : col_border_hi, 1.0f * sc);
                        ui.circle_filled(uictx.x + 11.0f * sc, sy + scard_h * 0.5f, 3.6f * sc, st_col, 12);
                        const std::string fname = std::filesystem::path(ent.script_path).filename().string();
                        const std::string badge = sst.reload_count > 1u
                            ? std::format("{}  (v{})", fname, sst.reload_count)
                            : fname;
                        ui.text(uictx.x + 21.0f * sc, uictx.text_y(sy, scard_h, theme.font_label * sc),
                                renderer::ui_fit_label(ui, badge, theme.font_label * sc, uictx.w - 30.0f * sc),
                                theme.font_label * sc, col_text);
                        uictx.y += scard_h + 5.0f * sc;

                        if (sst.has_error && !sst.last_error.empty()) {
                            const f32 eh = 24.0f * sc;
                            ui.rect_rounded(uictx.x, uictx.y, uictx.w, eh, 5.0f * sc,
                                            renderer::ui_alpha(col_danger, 0.16f), col_danger, 1.0f * sc);
                            ui.text(uictx.x + 6.0f * sc, uictx.text_y(uictx.y, eh, theme.font_caption * sc),
                                    renderer::ui_fit_label(ui, sst.last_error, theme.font_caption * sc, uictx.w - 12.0f * sc),
                                    theme.font_caption * sc, col_danger);
                            uictx.y += eh + 5.0f * sc;
                        }

                        if (uictx.toggle_row("Script Active", ent.script_enabled, col_accent)) {
                            scene_dirty = true;
                        }
                        if (uictx.toggle_row("Run in Editor (Live)", ent.script_run_in_editor, col_accent)) {
                            scene_dirty = true;
                        }

                        const f32 bw3 = (uictx.w - 8.0f * sc) / 3.0f;
                        const f32 by = uictx.y;
                        const f32 bh = 24.0f * sc;
                        if (btn(uictx.x, by, bw3, bh, "Hot-Reload", false, col_green, theme.font_label)) {
                            const auto abs_p = resolve_script_path(ent.script_path);
                            if (script_engine_.ensure_loaded(uid, abs_p, true)) {
                                toast("Hot-Reloaded: " + fname);
                            } else {
                                toast("Lua Reload Error - check Inspector / Output Log");
                            }
                        }
                        if (btn(uictx.x + bw3 + 4.0f * sc, by, bw3, bh, "Edit .lua", false, col_accent, theme.font_label)) {
                            open_external_file(resolve_script_path(ent.script_path));
                        }
                        if (btn(uictx.x + (bw3 + 4.0f * sc) * 2.0f, by, bw3, bh, "Detach", false, col_danger, theme.font_label)) {
                            ent.script_path.clear();
                            ent.script_run_in_editor = false;
                            script_engine_.remove_entity(uid);
                            scene_dirty = true;
                            toast("Detached Lua script");
                        }
                        uictx.y += bh + 6.0f * sc;
                    } else {
                        ui.text(uictx.x, uictx.y + 1.0f * sc, "Add behaviour", theme.font_label * sc, col_muted);
                        uictx.y += 18.0f * sc;
                    }

                    // 4 One-Click AI-Ready Lua Behavior Templates (auto-creates in Assets/Scripts/ + attaches!)
                    const f32 bw2 = (uictx.w - 4.0f * sc) * 0.5f;
                    const f32 th_b = 23.0f * sc;
                    if (btn(uictx.x, uictx.y, bw2, th_b, "+ Spin / Hover", false, col_lua, theme.font_label)) {
                        create_and_attach_script(ent, nova::scripting::ScriptTemplate::SpinHover);
                    }
                    if (btn(uictx.x + bw2 + 4.0f * sc, uictx.y, bw2, th_b, "+ Auto Door", false, col_accent, theme.font_label)) {
                        create_and_attach_script(ent, nova::scripting::ScriptTemplate::ProximityDoor);
                    }
                    uictx.y += th_b + 4.0f * sc;
                    if (btn(uictx.x, uictx.y, bw2, th_b, "+ Flicker Light", false, col_amber, theme.font_label)) {
                        create_and_attach_script(ent, nova::scripting::ScriptTemplate::FlickerLight);
                    }
                    if (btn(uictx.x + bw2 + 4.0f * sc, uictx.y, bw2, th_b, "+ Look At Player", false, col_green, theme.font_label)) {
                        create_and_attach_script(ent, nova::scripting::ScriptTemplate::LookAtPlayer);
                    }
                    uictx.y += th_b + 4.0f * sc;
                    if (btn(uictx.x, uictx.y, bw2, th_b, "+ Key Pickup", false, Vec4{0.18f, 0.94f, 0.72f, 1.0f}, theme.font_label)) {
                        create_and_attach_script(ent, nova::scripting::ScriptTemplate::KeyPickup);
                    }
                    if (btn(uictx.x + bw2 + 4.0f * sc, uictx.y, bw2, th_b, "+ Raycast Blaster", false, col_danger, theme.font_label)) {
                        create_and_attach_script(ent, nova::scripting::ScriptTemplate::RaycastShooter);
                    }
                    uictx.y += th_b + 4.0f * sc;
                }
            }

            // ---- 6. NOVA SMART ACTOR / PREFAB COMPONENT (Clean, Context-Aware AAA Unreal/Unity Layout!)
            if (has_smart_comp) {
                const Vec4 col_smart{0.18f, 0.94f, 0.72f, 1.0f};
                if (uictx.collapsing_section("Smart Actor / Prefab", renderer::UiIcon::Layers, sec_obj_smart_, col_smart)) {
                    ent.smart->enabled = true;
                    const f32 bh = 23.0f * sc;
                    const f32 bw2 = (uictx.w - 6.0f * sc) * 0.5f;

                    // 0) Direct 1-Click jump into unified NOVA Actor Studio (Overview / Graph / Physics / Animator / Audio / UI / AI)
                    if (btn(uictx.x, uictx.y, uictx.w, bh, "Open in Actor Studio...", false, col_smart, theme.font_label)) {
                        open_actor_studio_entity(selected);
                    }
                    uictx.y += bh + 6.0f * sc;

                    // 1) Prefab Asset Bar (Clean 1-line badge + Apply / Revert / Unpack)
                    if (!ent.smart->prefab_path.empty()) {
                        std::string pfn = std::filesystem::path(ent.smart->prefab_path).filename().string();
                        constexpr std::string_view kSfx = ".nova.prefab.json";
                        if (pfn.size() > kSfx.size() && pfn.ends_with(kSfx)) pfn.resize(pfn.size() - kSfx.size());
                        ui.rect_rounded(uictx.x, uictx.y, uictx.w, 22.0f * sc, 5.0f * sc,
                                        theme.panel_header, col_smart, 1.0f * sc);
                        ui.text(uictx.x + 8.0f * sc, uictx.text_y(uictx.y, 22.0f * sc, theme.font_caption * sc),
                                "ACTOR: " + clip_name(pfn, 28), theme.font_caption * sc, col_smart);
                        uictx.y += 27.0f * sc;
                        const f32 bw3 = (uictx.w - 8.0f * sc) / 3.0f;
                        if (btn(uictx.x, uictx.y, bw3, bh, "Apply", false, col_smart, theme.font_label)) {
                            apply_smart_actor_to_prefab(selected, world);
                        }
                        if (btn(uictx.x + bw3 + 4.0f * sc, uictx.y, bw3, bh, "Revert", false, col_amber, theme.font_label)) {
                            revert_smart_actor_from_prefab(selected, world);
                            uictx.end_scroll();
                            return win_action;
                        }
                        if (btn(uictx.x + (bw3 + 4.0f * sc) * 2.0f, uictx.y, bw3, bh, "Unpack", false, col_muted, theme.font_label)) {
                            ent.smart->prefab_path.clear();
                            ent.smart->override_mask = 0u;
                            ent.smart->overrides_known = false;
                            toast("Unpacked Smart Actor from prefab asset");
                        }
                        uictx.y += bh + 8.0f * sc;

                        // Instance overrides: fields this instance keeps when the prefab changes; revert one by one.
                        refresh_smart_overrides(ent);
                        if (!ent.smart->prefab_path.empty() && ent.smart->override_mask != 0u) {
                            const auto fields = smart_override_fields();
                            const f32 rh = 20.0f * sc;
                            ui.text(uictx.x + 2.0f * sc, uictx.text_y(uictx.y, rh, theme.font_caption * sc),
                                    std::format("OVERRIDES ({})", nova::editor::override_count(ent.smart->override_mask)),
                                    theme.font_caption * sc, col_amber);
                            uictx.y += rh;
                            for (usize fi = 0; fi < fields.size(); ++fi) {
                                if ((ent.smart->override_mask & nova::editor::override_bit(fi)) == 0u) continue;
                                const std::string label(fields[fi].label);
                                ui.text(uictx.x + 10.0f * sc, uictx.text_y(uictx.y, rh, theme.font_caption * sc),
                                        "- " + label, theme.font_caption * sc, col_amber);
                                const f32 rbw = 64.0f * sc;
                                if (btn(uictx.x + uictx.w - rbw, uictx.y, rbw, rh, "Revert", false, col_muted, theme.font_caption)) {
                                    if (const CraftEntity* ref = prefab_reference_for(ent)) {
                                        push_undo("Revert override " + label);
                                        nova::editor::revert_override(fields, ent, *ref, ent.smart->override_mask, fi);
                                        ent.smart->health = ent.smart->max_health;
                                    }
                                }
                                uictx.y += rh + 2.0f * sc;
                            }
                            uictx.y += 6.0f * sc;
                        }
                    } else {
                        if (btn(uictx.x, uictx.y, uictx.w, bh, "Save as Smart Actor (.prefab)", false, col_smart, theme.font_label)) {
                            (void)save_selected_as_smart_actor(world);
                        }
                        uictx.y += bh + 8.0f * sc;
                    }

                    // 2) Clean 1-Line Role Dropdown (expands ONLY when clicked — zero button wall!)
                    {
                        const std::string rbtn = std::string("Role:  ") + smart_role_label(ent.smart->role) +
                                                 (smart_role_picker_open_ ? "   [-]" : "   [+]");
                        if (btn(uictx.x, uictx.y, uictx.w, bh, rbtn, smart_role_picker_open_, col_accent, theme.font_label)) {
                            smart_role_picker_open_ = !smart_role_picker_open_;
                        }
                        uictx.y += bh + 6.0f * sc;
                        if (smart_role_picker_open_) {
                            struct RoleOpt { SmartActorRole role; const char* lbl; };
                            static constexpr RoleOpt kRoles[] = {
                                {SmartActorRole::ExplosiveBarrel,  "Explosive Barrel"},
                                {SmartActorRole::InteractiveDoor,  "Interactive Door"},
                                {SmartActorRole::TacticalCover,    "Tactical Cover"},
                                {SmartActorRole::SecurityTurret,   "Security Turret"},
                                {SmartActorRole::KeypadSwitch,     "Keypad Switch"},
                                {SmartActorRole::TriggerZone,      "Trigger Zone"},
                                {SmartActorRole::EnemyGuard,       "Enemy Guard"},
                                {SmartActorRole::MedkitPickup,     "Medkit (+HP)"},
                                {SmartActorRole::ElevatorPlatform, "Elevator Lift"},
                                {SmartActorRole::CustomPrefab,     "Custom Actor"},
                            };
                            for (usize ri = 0; ri < std::size(kRoles); ri += 2) {
                                for (usize c = 0; c < 2 && (ri + c) < std::size(kRoles); ++c) {
                                    const auto& opt = kRoles[ri + c];
                                    const bool on = (ent.smart->role == opt.role);
                                    if (btn(uictx.x + static_cast<f32>(c) * (bw2 + 6.0f * sc), uictx.y, bw2, 21.0f * sc,
                                            opt.lbl, on, col_smart, theme.font_caption)) {
                                        ent.smart->role = opt.role;
                                        smart_role_picker_open_ = false;
                                        if (opt.role == SmartActorRole::ExplosiveBarrel) {
                                            ent.smart->destructible = true; ent.smart->explosive = true;
                                            ent.smart->max_health = 45.0f; ent.smart->health = 45.0f;
                                        } else if (opt.role == SmartActorRole::InteractiveDoor) {
                                            ent.smart->interactable = true; ent.smart->interact_prompt = "Open Door";
                                        } else if (opt.role == SmartActorRole::TacticalCover) {
                                            ent.smart->destructible = true; ent.smart->ai_cover_slot = true; ent.smart->vaultable = true;
                                        } else if (opt.role == SmartActorRole::SecurityTurret) {
                                            ent.smart->destructible = true; ent.smart->explosive = true;
                                            ent.smart->interactable = true; ent.smart->interact_prompt = "Hack Turret";
                                        } else if (opt.role == SmartActorRole::KeypadSwitch) {
                                            ent.smart->interactable = true; ent.smart->interact_prompt = "Activate Keypad";
                                        } else if (opt.role == SmartActorRole::TriggerZone) {
                                            ent.smart->auto_trigger = true; ent.smart->interactable = false; ent.has_collider = false;
                                        } else if (opt.role == SmartActorRole::EnemyGuard) {
                                            ent.smart->interactable = false; ent.has_collider = false;
                                        } else if (opt.role == SmartActorRole::MedkitPickup) {
                                            ent.smart->max_health = 40.0f; ent.smart->trigger_radius = 1.45f; ent.has_collider = false;
                                        } else if (opt.role == SmartActorRole::ElevatorPlatform) {
                                            ent.smart->interactable = true; ent.smart->interact_prompt = "Ride Elevator";
                                            ent.smart->open_amount = 4.2f; ent.smart->open_speed = 1.6f;
                                        }
                                    }
                                }
                                uictx.y += 24.0f * sc;
                            }
                            uictx.y += 4.0f * sc;
                        }
                    }

                    // 3) Context-Aware Parameters ONLY (shows ONLY what belongs to THIS Actor Role!)
                    const auto r = ent.smart->role;
                    if (r == SmartActorRole::ExplosiveBarrel) {
                        if (uictx.property_slider(7401, "Health", ent.smart->max_health, 10.0f, 300.0f, col_amber, "%.0f HP"))
                            ent.smart->health = ent.smart->max_health;
                        (void)uictx.property_slider(7402, "Blast Radius", ent.smart->blast_radius, 2.0f, 22.0f, col_danger, "%.1f m");
                        (void)uictx.property_slider(7403, "Blast TNT", ent.smart->blast_tnt_kg, 0.5f, 25.0f, col_danger, "%.1f kg");
                    } else if (r == SmartActorRole::InteractiveDoor) {
                        if (btn(uictx.x, uictx.y, bw2, 22.0f * sc, ent.smart->door_sliding ? "Motion: Slide" : "Motion: Hinge",
                                ent.smart->door_sliding, col_accent, theme.font_caption)) {
                            ent.smart->door_sliding = !ent.smart->door_sliding;
                            ent.smart->open_amount = ent.smart->door_sliding ? 1.25f : 95.0f;
                        }
                        if (btn(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 22.0f * sc, ent.smart->locked_actor ? "Locked: YES" : "Locked: NO",
                                ent.smart->locked_actor, col_danger, theme.font_caption)) {
                            ent.smart->locked_actor = !ent.smart->locked_actor;
                        }
                        uictx.y += 27.0f * sc;
                        if (btn(uictx.x, uictx.y, uictx.w, 22.0f * sc, ent.smart->auto_trigger ? "Auto-Open on Approach: ON" : "Auto-Open on Approach: OFF",
                                ent.smart->auto_trigger, col_smart, theme.font_caption)) {
                            ent.smart->auto_trigger = !ent.smart->auto_trigger;
                        }
                        uictx.y += 27.0f * sc;
                        (void)uictx.property_slider(7405, ent.smart->door_sliding ? "Slide Dist" : "Open Angle",
                                                    ent.smart->open_amount, ent.smart->door_sliding ? 0.4f : 30.0f,
                                                    ent.smart->door_sliding ? 4.0f : 150.0f, col_smart,
                                                    ent.smart->door_sliding ? "%.2f m" : "%.0f deg");
                        (void)uictx.property_slider(7406, "Open Speed", ent.smart->open_speed, 0.8f, 10.0f, col_accent, "%.1f");
                        (void)uictx.property_slider(7404, "Trigger Dist", ent.smart->trigger_radius, 1.0f, 8.0f, col_smart, "%.1f m");
                    } else if (r == SmartActorRole::TacticalCover) {
                        if (btn(uictx.x, uictx.y, bw2, 22.0f * sc, ent.smart->ai_cover_slot ? "AI Cover: ON" : "AI Cover: OFF",
                                ent.smart->ai_cover_slot, col_green, theme.font_caption)) {
                            ent.smart->ai_cover_slot = !ent.smart->ai_cover_slot;
                        }
                        if (btn(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 22.0f * sc, ent.smart->vaultable ? "Vaultable: ON" : "Vaultable: OFF",
                                ent.smart->vaultable, col_accent, theme.font_caption)) {
                            ent.smart->vaultable = !ent.smart->vaultable;
                        }
                        uictx.y += 27.0f * sc;
                        if (uictx.property_slider(7401, "Cover Health", ent.smart->max_health, 20.0f, 500.0f, col_amber, "%.0f HP"))
                            ent.smart->health = ent.smart->max_health;
                    } else if (r == SmartActorRole::SecurityTurret) {
                        if (uictx.property_slider(7401, "Turret HP", ent.smart->max_health, 20.0f, 300.0f, col_amber, "%.0f HP"))
                            ent.smart->health = ent.smart->max_health;
                        (void)uictx.property_slider(7407, "Scan Arc", ent.smart->scan_arc_deg, 15.0f, 160.0f, col_danger, "%.0f deg");
                        (void)uictx.property_slider(7408, "Scan Range", ent.smart->scan_range, 4.0f, 35.0f, col_danger, "%.1f m");
                    } else if (r == SmartActorRole::MedkitPickup) {
                        (void)uictx.property_slider(7409, "Heal Amount", ent.smart->max_health, 10.0f, 100.0f, col_green, "+%.0f HP");
                        (void)uictx.property_slider(7404, "Pickup Dist", ent.smart->trigger_radius, 0.8f, 4.0f, col_smart, "%.1f m");
                    } else if (r == SmartActorRole::ElevatorPlatform) {
                        if (btn(uictx.x, uictx.y, uictx.w, 22.0f * sc, ent.smart->auto_trigger ? "Auto-Ride on Step: ON" : "Auto-Ride on Step: OFF",
                                ent.smart->auto_trigger, col_smart, theme.font_caption)) {
                            ent.smart->auto_trigger = !ent.smart->auto_trigger;
                        }
                        uictx.y += 27.0f * sc;
                        (void)uictx.property_slider(7410, "Lift Height", ent.smart->open_amount, 1.0f, 18.0f, col_accent, "%.1f m");
                        (void)uictx.property_slider(7411, "Lift Speed", ent.smart->open_speed, 0.5f, 8.0f, col_accent, "%.1f m/s");
                        (void)uictx.property_slider(7404, "Interact Dist", ent.smart->trigger_radius, 1.0f, 5.0f, col_smart, "%.1f m");
                    } else if (r == SmartActorRole::KeypadSwitch || r == SmartActorRole::TriggerZone) {
                        (void)uictx.property_slider(7404, "Trigger Radius", ent.smart->trigger_radius, 1.0f, 12.0f, col_smart, "%.1f m");
                    } else if (r == SmartActorRole::EnemyGuard) {
                        ui.text(uictx.x + 2.0f * sc, uictx.y + 2.0f * sc,
                                "Spawns live patrolling Smart AI on Play [F5]", theme.font_caption * sc, col_muted);
                        uictx.y += 20.0f * sc;
                        // Which character the guard spawns as: a .nova.pawn.json picked in the Content Browser.
                        const std::string pawn_lbl = ent.smart->ai_pawn_asset.empty()
                            ? std::string("Pawn: Default guard")
                            : "Pawn: " + clip_name(std::filesystem::path(ent.smart->ai_pawn_asset).filename().string(), 30);
                        ui.text(uictx.x + 2.0f * sc, uictx.y + 2.0f * sc, pawn_lbl, theme.font_caption * sc, col_text);
                        uictx.y += 20.0f * sc;
                        const f32 pbw = (uictx.w - 4.0f * sc) * 0.5f;
                        const bool sel_is_pawn = cb_selected_rel_.ends_with(".nova.pawn.json");
                        if (btn(uictx.x, uictx.y, pbw, bh, sel_is_pawn ? "Use Selected Pawn" : "Select a .pawn first",
                                false, sel_is_pawn ? col_accent : col_muted, theme.font_label) && sel_is_pawn) {
                            push_undo("Set Guard Pawn");
                            ent.smart->ai_pawn_asset = cb_selected_rel_;
                            toast("Guard will spawn as " + cb_selected_rel_);
                        }
                        if (btn(uictx.x + pbw + 4.0f * sc, uictx.y, pbw, bh, "Default", false, col_muted, theme.font_label) &&
                            !ent.smart->ai_pawn_asset.empty()) {
                            push_undo("Reset Guard Pawn");
                            ent.smart->ai_pawn_asset.clear();
                        }
                        uictx.y += bh + 6.0f * sc;
                        // Phase G: how it patrols, and its path drawn in the level
                        auto& gb = ent.smart->ai_brain;
                        const int cur_pm = static_cast<int>(gb.patrol_mode);
                        const int pick_pm = uictx.segmented_row({"Wander", "Path", "Stand"}, cur_pm, col_green);
                        if (pick_pm >= 0 && pick_pm != cur_pm) {
                            push_undo("Guard Patrol Mode");
                            gb.patrol_mode = static_cast<gameplay::actor::AiPatrolMode>(pick_pm);
                        }
                        const bool drawing_path = patrol_draw_guid_ == ent.guid;
                        if (btn(uictx.x, uictx.y, pbw, bh, drawing_path ? "Finish Path" : "Draw Patrol Path", drawing_path,
                                col_green, theme.font_label)) {
                            if (drawing_path) patrol_draw_guid_ = 0;
                            else begin_patrol_draw(ent);
                        }
                        if (btn(uictx.x + pbw + 4.0f * sc, uictx.y, pbw, bh, "Clear Path", false, col_muted, theme.font_label) &&
                            !gb.patrol_points.empty()) {
                            push_undo("Clear Patrol Path");
                            gb.patrol_points.clear();
                        }
                        uictx.y += bh + 4.0f * sc;
                        const std::string path_lbl = gb.patrol_points.empty()
                            ? std::string("No patrol points")
                            : std::format("{} patrol point{}{}", gb.patrol_points.size(), gb.patrol_points.size() == 1u ? "" : "s",
                                          gb.patrol_mode == gameplay::actor::AiPatrolMode::Path ? "" : " (used in Path mode)");
                        ui.text(uictx.x + 2.0f * sc, uictx.y + 2.0f * sc, path_lbl, theme.font_caption * sc, col_muted);
                        uictx.y += 16.0f * sc;
                        ui.text(uictx.x + 2.0f * sc, uictx.y + 2.0f * sc, "Sight, health, flee: Actor Studio > AI & Tactical",
                                theme.font_caption * sc, col_muted);
                        uictx.y += 20.0f * sc;
                    }
                    uictx.y += 4.0f * sc;

                    // 4) Collapsible Event Wiring Drawer (auto-expanded for Keypad/Trigger or if already wired!)
                    const bool has_wire = (ent.smart->link_target_guid != 0u || ent.smart->link_target_guid_2 != 0u);
                    const bool show_wiring = smart_wiring_open_ || has_wire ||
                                             r == SmartActorRole::KeypadSwitch || r == SmartActorRole::TriggerZone ||
                                             (smart_link_picking_active_ && smart_link_sender_idx_ == selected);
                    {
                        const std::string wlbl = has_wire ? "Event Wiring  (Linked)" : (show_wiring ? "Event Wiring  [-]" : "Event Wiring  [+]");
                        if (btn(uictx.x, uictx.y, uictx.w, 22.0f * sc, wlbl, has_wire, has_wire ? col_smart : col_muted, theme.font_caption)) {
                            smart_wiring_open_ = !show_wiring;
                        }
                        uictx.y += 27.0f * sc;
                        if (show_wiring) {
                            const int tidx = find_entity_by_guid(ent.smart->link_target_guid);
                            const int tidx2 = find_entity_by_guid(ent.smart->link_target_guid_2);
                            const std::string tname = (tidx >= 0 && tidx < static_cast<int>(entities.size()))
                                                          ? entities[static_cast<usize>(tidx)].name : "None";
                            const std::string tname2 = (tidx2 >= 0 && tidx2 < static_cast<int>(entities.size()))
                                                           ? entities[static_cast<usize>(tidx2)].name : "None";
                            ui.text(uictx.x + 2.0f * sc, uictx.y,
                                    "#1: " + clip_name(tname, 14) + "   #2: " + clip_name(tname2, 12),
                                    theme.font_caption * sc, has_wire ? col_smart : col_muted);
                            uictx.y += 17.0f * sc;
                            if (has_wire) {
                                std::string wl = std::string("Action: ") + smart_link_action_label(ent.smart->link_action);
                                if (ent.smart->signal_delay_sec > 0.05f) wl += std::format("  |  {:.1f}s", ent.smart->signal_delay_sec);
                                ui.text(uictx.x + 2.0f * sc, uictx.y, wl, theme.font_caption * sc, col_amber);
                                uictx.y += 17.0f * sc;
                            }
                            // Wires are edited in the Level Wiring graph (Phase C.6); the drawer only summarises them.
                            if (btn(uictx.x, uictx.y, bw2, 22.0f * sc, "Edit in Level Wiring", false, col_accent, theme.font_caption)) {
                                open_level_wiring(dock_split_mode_);
                                level_wiring_.sel_node = ensure_entity_guid(ent);
                                level_wiring_.wire_sender = 0u;
                                level_wiring_.wire_slot = -1;
                            }
                            if (btn(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 22.0f * sc, "Test Signal", false, col_smart, theme.font_caption)) {
                                dispatch_smart_signal(selected, cam.position, world, true);
                            }
                            uictx.y += 28.0f * sc;
                        }
                    }

                    // 5) Collapsible Advanced Capabilities & Lua Event Script Drawer (cleanly tucked away!)
                    const bool show_adv = smart_advanced_open_ || (r == SmartActorRole::CustomPrefab);
                    if (btn(uictx.x, uictx.y, uictx.w, 21.0f * sc,
                            show_adv ? "Advanced Capabilities & Lua  [-]" : "Advanced Capabilities & Lua  [+]",
                            false, col_muted, theme.font_caption)) {
                        smart_advanced_open_ = !show_adv;
                    }
                    uictx.y += 26.0f * sc;
                    if (show_adv) {
                        if (btn(uictx.x, uictx.y, bw2, 21.0f * sc, ent.smart->destructible ? "Destructible: ON" : "Destructible: OFF",
                                ent.smart->destructible, col_amber, theme.font_caption)) ent.smart->destructible = !ent.smart->destructible;
                        if (btn(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 21.0f * sc, ent.smart->explosive ? "Explosive: ON" : "Explosive: OFF",
                                ent.smart->explosive, col_danger, theme.font_caption)) {
                            ent.smart->explosive = !ent.smart->explosive;
                            if (ent.smart->explosive) ent.smart->destructible = true;
                        }
                        uictx.y += 25.0f * sc;
                        if (btn(uictx.x, uictx.y, bw2, 21.0f * sc, ent.smart->interactable ? "Interact [E]: ON" : "Interact [E]: OFF",
                                ent.smart->interactable, col_smart, theme.font_caption)) ent.smart->interactable = !ent.smart->interactable;
                        if (btn(uictx.x + bw2 + 6.0f * sc, uictx.y, bw2, 21.0f * sc, ent.smart->ai_cover_slot ? "AI Cover: ON" : "AI Cover: OFF",
                                ent.smart->ai_cover_slot, col_green, theme.font_caption)) ent.smart->ai_cover_slot = !ent.smart->ai_cover_slot;
                        uictx.y += 25.0f * sc;
                        if (btn(uictx.x, uictx.y, uictx.w, 22.0f * sc, "+ New Event Script (.lua)", false, theme.domain_script, theme.font_caption)) {
                            (void)create_smart_actor_event_script(selected);
                        }
                        uictx.y += 27.0f * sc;
                    }
                }
            }

            // Commit the undo probe. Re-resolve by index + guid: Revert/Unpack above may have
            // deleted or respawned entities, which invalidates `ent`.
            if (editor_mode && gameplay_undo_serial == undo_push_serial_ && gameplay_undo_idx >= 0 &&
                gameplay_undo_idx < static_cast<int>(entities.size())) {
                CraftEntity& probed = entities[static_cast<usize>(gameplay_undo_idx)];
                if (probed.guid == sel_guid && gameplay_fields_differ(gameplay_undo_before, probed)) {
                    const EntityGameplaySlice gameplay_undo_after = EntityGameplaySlice::capture(probed);
                    gameplay_undo_before.apply_to(probed);
                    push_undo_coalesced(0x9A3E000000000000ull ^ probed.guid, "Edit Gameplay " + probed.name);
                    gameplay_undo_after.apply_to(probed);
                }
            }

            // ---- + Add Component (only lists what this object does not have yet)
            if (insp_q.empty() && (!has_script_comp || !has_physics_comp || !has_smart_comp)) {
                const f32 th_ac = 26.0f * sc;
                if (btn(uictx.x, uictx.y, uictx.w, th_ac, add_component_open_ ? "-  Add Component" : "+  Add Component",
                        add_component_open_, col_accent, theme.font_label)) {
                    add_component_open_ = !add_component_open_;
                }
                uictx.y += th_ac + 4.0f * sc;
                if (add_component_open_) {
                    const int n_avail = (!has_script_comp ? 1 : 0) + (!has_physics_comp ? 1 : 0) + (!has_smart_comp ? 1 : 0);
                    const f32 bw_ac = (uictx.w - 4.0f * sc * static_cast<f32>(std::max(0, n_avail - 1))) / static_cast<f32>(std::max(1, n_avail));
                    f32 xo = 0.0f;
                    if (!has_smart_comp) {
                        if (btn(uictx.x + xo, uictx.y, bw_ac, th_ac, "Smart Actor", false, Vec4{0.18f, 0.94f, 0.72f, 1.0f}, theme.font_label)) {
                            ent.smart->enabled = true;
                            if (ent.smart->role == SmartActorRole::None) ent.smart->role = SmartActorRole::CustomPrefab;
                            comp_smart_guid_ = sel_guid; sec_obj_smart_ = true; add_component_open_ = false;
                        }
                        xo += bw_ac + 4.0f * sc;
                    }
                    if (!has_script_comp) {
                        if (btn(uictx.x + xo, uictx.y, bw_ac, th_ac, "Script (Lua)", false, theme.domain_script, theme.font_label)) {
                            comp_script_guid_ = sel_guid; sec_obj_script_ = true; add_component_open_ = false;
                        }
                        xo += bw_ac + 4.0f * sc;
                    }
                    if (!has_physics_comp) {
                        if (btn(uictx.x + xo, uictx.y, bw_ac, th_ac, "Physics", false, col_green, theme.font_label)) {
                            comp_physics_guid_ = sel_guid; sec_obj_physics_ = true; add_component_open_ = false;
                        }
                    }
                    uictx.y += th_ac + 6.0f * sc;
                }
            }

            // Bind `iy` to scroll cursor `uictx.y` and `iw` to `uictx.w` for all specialized entity sections below!
            f32& iy_orig = iy; (void)iy_orig;
            iy = iy_s;
            const f32 iw_saved = iw; (void)iw_saved;
            // Sync specialized editors (Camera / Pawn / MegaLights / Water / Cloth / Wall / Bottle / Strike / Terrain / UV / PBR)
            // directly onto `uictx.y` inside the scroll container!
            const f32 sp_start_y = iy_s; (void)sp_start_y;
            if (prop_matches("camera lens focal aperture dof pawn light intensity ies water wave cloth wind wall blast bottle liquid glass strike missile terrain uv texture tile offset pom pbr normal roughness ao paint")) {
            // Note: Specialized sections below advance `iy`; we sync `uictx.y = iy` cleanly at end of block!

