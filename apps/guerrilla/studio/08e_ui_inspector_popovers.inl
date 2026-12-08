        // (Only on pages built from sections; the empty-selection overview has nothing to filter.)
        const bool insp_searchable = inspector_tab != InspectorTab::Object ||
                                     (selected >= 0 && selected < static_cast<int>(entities.size()));
        if (!insp_q.empty() && uictx.filter_hits == 0 && insp_searchable) {
            // Below whatever fixed header the page still shows (object name, mesh stats...).
            const f32 ny = std::clamp(uictx.y, scroll_top + 18.0f * sc, std::max(scroll_top + 18.0f * sc, scroll_top + scroll_h - 64.0f * sc));
            ui.icon(renderer::UiIcon::Search, ix + iw * 0.5f, ny + 8.0f * sc, 16.0f * sc, col_muted);
            const std::string nr = std::format("No properties match \"{}\"", clip_name(insp_filter_, 22));
            const f32 nfs = theme.font_label * sc;
            ui.text(ix + (iw - ui.measure_text(nr, nfs)) * 0.5f, ny + 24.0f * sc, nr, nfs, col_text);
            const std::string_view hint = "Try another word, or press Esc to clear";
            const f32 hfs = theme.font_caption * sc;
            ui.text(ix + (iw - ui.measure_text(hint, hfs)) * 0.5f, ny + 42.0f * sc, hint, hfs, col_muted);
        }
        uictx.filter = {};
        uictx.filter_section.clear();
        uictx.filter_keywords = nullptr;
        uictx.filter_learned = nullptr;

        // ---- PINNED FROSTED CONTEXT HELP FOOTER (Exact FrostEd Property Help Box at bottom of Inspector!)
        {
            const f32 hy = ry_top + insp_h - help_h;
            ui.rect(rx + rail_r_w + 1.0f * sc, hy, right_w - rail_r_w - 2.0f * sc, 1.0f * sc, col_border);
            ui.rect_rounded(ix, hy + 5.0f * sc, iw, help_h - 10.0f * sc, 6.0f * sc, col_well, col_border, 1.0f * sc);
            const std::string_view h_title = !uictx.help_title.empty() ? std::string_view(uictx.help_title) : std::string_view(insp_title);
            const std::string_view h_desc  = !uictx.help_desc.empty()  ? std::string_view(uictx.help_desc)
                                           : (!uictx.tooltip_text.empty() ? std::string_view(uictx.tooltip_text)
                                                                          : std::string_view("Hover any property for guidance. Click X/Y/Z fields to type exact values or drag to scrub."));
            ui.text(ix + 8.0f * sc, hy + 10.0f * sc, renderer::ui_fit_label(ui, h_title, theme.font_label * sc, iw - 28.0f * sc), theme.font_label * sc, renderer::kNovaStudioTheme.accent_text);
            ui.text(ix + iw - 14.0f * sc, hy + 10.0f * sc, "?", theme.font_label * sc, col_muted);
            // Word-wrap up to 2 crisp lines inside the help box
            const f32 dfs = 10.6f * sc;
            const f32 max_dw = iw - 16.0f * sc;
            std::string line1(h_desc), line2;
            if (ui.measure_text(line1, dfs) > max_dw) {
                usize split = line1.size();
                while (split > 8 && ui.measure_text(line1.substr(0, split), dfs) > max_dw) --split;
                const usize sp = line1.rfind(' ', split);
                if (sp != std::string::npos && sp > 6) split = sp;
                line2 = renderer::ui_fit_label(ui, line1.substr(split + (line1[split] == ' ' ? 1 : 0)), dfs, max_dw);
                line1 = line1.substr(0, split);
            }
            ui.text(ix + 8.0f * sc, hy + 25.0f * sc, line1, dfs, col_muted);
            if (!line2.empty()) ui.text(ix + 8.0f * sc, hy + 38.0f * sc, line2, dfs, col_muted);
        }

        } // end if (right_panel_open)

        // ---- 4. FLOATING DRAG CARD PREVIEW UNDER CURSOR (Prefabs & Content Browser Assets!)
        if (dragging_prefab_ >= 0 && dragging_prefab_ < static_cast<int>(prefabs_.size())) {
            const auto& pf = prefabs_[static_cast<usize>(dragging_prefab_)];
            const f32 gw = 110 * sc, gh = 86 * sc;
            ui.rect_shadow(mx - gw * 0.5f, my - gh * 0.5f + 6.0f * sc, gw, gh, theme.radius_lg * sc, 22.0f * sc, renderer::ui_alpha(theme.shadow, 0.55f));
            ui.rect_rounded(mx - gw * 0.5f, my - gh * 0.5f, gw, gh, theme.radius_lg * sc, col_card, col_accent, 1.5f * sc);
            if (pf.thumb.valid()) {
                ui.textured_rect(mx - gw * 0.5f + 6 * sc, my - gh * 0.5f + 6 * sc, gw - 12 * sc, gh - 30 * sc, pf.thumb);
            }
            ui.text(mx - gw * 0.5f + 8 * sc, my + gh * 0.5f - 20 * sc, pf.label, theme.font_body * sc, col_text);
        } else if (cb_drag_.active() && cb_drag_started_) {
            const std::string dname = cb_drag_.path.filename().string();
            const f32 gw = std::clamp(ui.measure_text(dname, theme.font_body * sc) + 46.0f * sc, 110.0f * sc, 220.0f * sc);
            const f32 gh = 34.0f * sc;
            const f32 gx = mx + 12.0f * sc, gy = my - gh * 0.5f;
            ui.rect_shadow(gx, gy + 4.0f * sc, gw, gh, 8.0f * sc, 16.0f * sc, renderer::ui_alpha(theme.shadow, 0.60f));
            ui.rect_rounded(gx, gy, gw, gh, 8.0f * sc, col_selected, col_accent, 1.4f * sc);
            if (cb_drag_.kind == renderer::UiDragKind::AssetFolder) {
                ui.draw_folder(gx + 10.0f * sc, gy + (gh - 14.0f * sc) * 0.5f, 17.0f * sc, 14.0f * sc);
            } else {
                ui.icon(renderer::UiIcon::Cube, gx + 18.0f * sc, gy + gh * 0.5f, 15.0f * sc, col_accent);
            }
            ui.text(gx + 34.0f * sc, gy + (gh - 12.5f * sc) * 0.5f,
                    renderer::ui_fit_label(ui, dname, theme.font_body * sc, gw - 42.0f * sc), theme.font_body * sc, col_text);
        }

        // ---- 4B. NOVA CHRONO-TIMELINE LIVE SCRUBBER HUD (Interactive 150 FPS Time-Travel Bar!)
        if (editor_mode && !mesh_edit.active &&
            (chrono_hud_timer_ > 0.0f || chrono_hud_pinned_ || chrono_scrubbing_)) {
            if (undo_pending_ && !lmb_down && active_gizmo_axis_ < 0 &&
                (last_coalesce_tag_ == 0u || (ui_time_sec_ - last_coalesce_time_) > 0.85)) {
                flush_undo();
            }
            const usize n_nodes = chrono_nodes_.size();
            const f32 vp_w = std::max(160.0f * sc, vp_x1 - vp_x0);
            const f32 cw = std::min(480.0f * sc, vp_w - 48.0f * sc);
            if (cw >= 240.0f * sc && n_nodes > 0) {
                const f32 ch = 54.0f * sc;
                const f32 cx = vp_x0 + (vp_w - cw) * 0.5f;
                const f32 cy = vp_y1 - ch - (toast_timer > 0.0f ? 44.0f * sc : 14.0f * sc);
                const bool hov_hud = (mx >= cx && mx <= cx + cw && my >= cy && my <= cy + ch);
                if (hov_hud || chrono_scrubbing_) {
                    pointer_over_ui_ = true;
                    chrono_hud_timer_ = std::max(chrono_hud_timer_, 1.6f);
                }
                const f32 fade = (chrono_hud_pinned_ || chrono_scrubbing_ || hov_hud)
                    ? 1.0f
                    : std::clamp(chrono_hud_timer_ / 0.55f, 0.0f, 1.0f);

                const Vec4 cyan_hi = renderer::ui_alpha(col_accent, fade);
                const Vec4 amber_hi = renderer::ui_alpha(col_amber, fade);
                ui.rect_shadow(cx, cy + 4.0f * sc, cw, ch, 14.0f * sc, 18.0f * sc,
                               renderer::ui_alpha(theme.shadow, 0.52f * fade));
                ui.rect_rounded(cx, cy, cw, ch, 13.0f * sc,
                                renderer::ui_alpha(col_panel, 0.93f * fade),
                                renderer::ui_alpha(chrono_scrubbing_ ? amber_hi : cyan_hi, 0.62f * fade),
                                1.2f * sc);

                // Top header row: [● CHRONO]  step / total · Action Label   [Pin / Ctrl+H]
                const f32 hx = cx + 14.0f * sc;
                const f32 hy = cy + 8.0f * sc;
                ui.circle_filled(hx + 3.0f * sc, hy + 6.0f * sc, 3.2f * sc, chrono_scrubbing_ ? amber_hi : cyan_hi);
                ui.text(hx + 11.0f * sc, hy, "Chrono", theme.font_caption * sc, cyan_hi);
                const std::string& step_lbl = chrono_nodes_[std::min(chrono_cursor_, n_nodes - 1)].label;
                const std::string badge = std::format("{} / {}  ·  {}",
                                                      chrono_cursor_,
                                                      n_nodes > 0 ? n_nodes - 1 : 0,
                                                      step_lbl);
                const f32 badge_x = hx + 68.0f * sc;
                const f32 badge_max_w = std::max(60.0f * sc, cw - 178.0f * sc);
                ui.text(badge_x, hy - 0.5f * sc,
                        renderer::ui_fit_label(ui, badge, theme.font_label * sc, badge_max_w),
                        theme.font_label * sc, renderer::ui_alpha(col_text, 0.96f * fade));
                const std::string pin_lbl = chrono_hud_pinned_ ? "Pinned" : "Drag to Scrub";
                const f32 pin_w = ui.measure_text(pin_lbl, theme.font_caption * sc);
                const f32 pin_x = cx + cw - pin_w - 14.0f * sc;
                const bool hov_pin = mx >= pin_x - 4.0f * sc && mx <= cx + cw - 8.0f * sc &&
                                     my >= hy - 2.0f * sc && my <= hy + 14.0f * sc;
                ui.text(pin_x, hy + 0.5f * sc, pin_lbl, theme.font_caption * sc,
                        chrono_hud_pinned_ ? amber_hi : renderer::ui_alpha(hov_pin ? col_text : col_muted, 0.82f * fade));
                if (hov_pin && lmb_press) {
                    chrono_hud_pinned_ = !chrono_hud_pinned_;
                }

                // Bottom scrub row: [< Undo] [====●====] [Redo >]
                const f32 row_y = cy + 27.0f * sc;
                const f32 btn_w = 24.0f * sc;
                const f32 btn_h = 20.0f * sc;
                const f32 undo_x = cx + 10.0f * sc;
                const f32 redo_x = cx + cw - btn_w - 10.0f * sc;
                const bool can_u = chrono_cursor_ > 0;
                const bool can_r = chrono_cursor_ + 1 < n_nodes;
                const bool hov_u = can_u && mx >= undo_x && mx <= undo_x + btn_w && my >= row_y && my <= row_y + btn_h;
                const bool hov_r = can_r && mx >= redo_x && mx <= redo_x + btn_w && my >= row_y && my <= row_y + btn_h;
                ui.rect_rounded(undo_x, row_y, btn_w, btn_h, 6.0f * sc,
                                renderer::ui_alpha(hov_u ? col_card_hi : col_well, 0.92f * fade),
                                renderer::ui_alpha(can_u ? cyan_hi : col_border, 0.45f * fade), 1.0f * sc);
                ui.text(undo_x + 7.5f * sc, row_y + 3.0f * sc, "<", theme.font_body * sc,
                        renderer::ui_alpha(can_u ? col_text : col_muted, (can_u ? 0.95f : 0.4f) * fade));
                ui.rect_rounded(redo_x, row_y, btn_w, btn_h, 6.0f * sc,
                                renderer::ui_alpha(hov_r ? col_card_hi : col_well, 0.92f * fade),
                                renderer::ui_alpha(can_r ? cyan_hi : col_border, 0.45f * fade), 1.0f * sc);
                ui.text(redo_x + 8.0f * sc, row_y + 3.0f * sc, ">", theme.font_body * sc,
                        renderer::ui_alpha(can_r ? col_text : col_muted, (can_r ? 0.95f : 0.4f) * fade));
                if (hov_u && lmb_press) undo(world);
                if (hov_r && lmb_press) redo(world);

                // Interactive Scrub Track
                const f32 tx0 = undo_x + btn_w + 12.0f * sc;
                const f32 tx1 = redo_x - 12.0f * sc;
                const f32 tw = std::max(40.0f * sc, tx1 - tx0);
                const f32 ty = row_y + btn_h * 0.5f;
                const bool hov_track = mx >= tx0 - 8.0f * sc && mx <= tx1 + 8.0f * sc &&
                                       my >= row_y - 3.0f * sc && my <= row_y + btn_h + 3.0f * sc;
                if (hov_track && lmb_press) {
                    chrono_scrubbing_ = true;
                }
                if (!lmb_down) {
                    chrono_scrubbing_ = false;
                }
                if (chrono_scrubbing_ && n_nodes > 1) {
                    const f32 frac = std::clamp((mx - tx0) / tw, 0.0f, 1.0f);
                    const usize target = static_cast<usize>(std::lround(frac * static_cast<f32>(n_nodes - 1)));
                    if (target != chrono_cursor_) {
                        chrono_jump_to(target, world, false);
                    }
                }
                const f32 cur_frac = (n_nodes > 1)
                    ? static_cast<f32>(chrono_cursor_) / static_cast<f32>(n_nodes - 1)
                    : 1.0f;
                const f32 knob_x = tx0 + tw * cur_frac;

                // Track background + glowing filled past span
                ui.rect_rounded(tx0, ty - 2.5f * sc, tw, 5.0f * sc, 2.5f * sc,
                                renderer::ui_alpha(col_well, 0.95f * fade),
                                renderer::ui_alpha(col_border, 0.55f * fade), 0.8f * sc);
                if (knob_x > tx0 + 2.0f * sc) {
                    ui.rect_rounded(tx0, ty - 2.5f * sc, knob_x - tx0, 5.0f * sc, 2.5f * sc,
                                    renderer::ui_alpha(chrono_scrubbing_ ? amber_hi : cyan_hi, 0.82f * fade));
                }
                // Tick nodes along track (capped cleanly when > 32 nodes)
                const usize tick_stride = std::max<usize>(1, n_nodes / 28);
                for (usize i = 0; i < n_nodes; i += tick_stride) {
                    const f32 tf = (n_nodes > 1) ? static_cast<f32>(i) / static_cast<f32>(n_nodes - 1) : 1.0f;
                    const f32 nx = tx0 + tw * tf;
                    const bool past = (i <= chrono_cursor_);
                    ui.circle_filled(nx, ty, (i == chrono_cursor_ ? 3.5f : 2.0f) * sc,
                                     past ? renderer::ui_alpha(cyan_hi, 0.90f * fade)
                                          : renderer::ui_alpha(col_muted, 0.45f * fade));
                }
                // Glowing Playhead Orb
                ui.circle_filled(knob_x, ty, (chrono_scrubbing_ ? 8.5f : 6.8f) * sc,
                                 renderer::ui_alpha(chrono_scrubbing_ ? amber_hi : cyan_hi, 0.28f * fade));
                ui.circle_filled(knob_x, ty, (chrono_scrubbing_ ? 5.6f : 4.8f) * sc,
                                 chrono_scrubbing_ ? amber_hi : cyan_hi);
                ui.circle_filled(knob_x, ty, 2.0f * sc, Vec4{1.0f, 1.0f, 1.0f, fade});
            }
        } else {
            chrono_scrubbing_ = false;
        }

        // ---- 5. STATUS TOAST (centered neatly inside the bottom of the 3D Viewport above Content Browser!)
        if (toast_timer > 0.0f) {
            const f32 vp_w = std::max(120.0f * sc, vp_x1 - vp_x0);
            const f32 raw_bw = ui.measure_text(status_toast, theme.font_body * sc) + 34.0f * sc;
            if (raw_bw <= vp_w - 140.0f * sc) {
                const f32 bx = vp_x0 + (vp_w - raw_bw) * 0.5f;
                const f32 by_bot = vp_y1 - 38.0f * sc;
                ui.rect_shadow(bx, by_bot + 3.0f * sc, raw_bw, 28.0f * sc, 14.0f * sc, 14.0f * sc, renderer::ui_alpha(theme.shadow, 0.45f));
                ui.rect_rounded(bx, by_bot, raw_bw, 28.0f * sc, 14.0f * sc, renderer::ui_alpha(col_panel, 0.94f),
                                renderer::ui_alpha(col_green, 0.70f), 1.0f * sc);
                ui.circle_filled(bx + 12.0f * sc, by_bot + 14.0f * sc, 3.0f * sc, col_green);
                ui.text(bx + 21.0f * sc, by_bot + 6.5f * sc, status_toast, theme.font_body * sc, col_text);
            }
        }
        draw_import_progress_bar(ui, sw, sh, sc, mx, my, lmb_press);
        uictx.draw_tooltip();

        // ---- 6. TOP-MOST POPOVERS (Context Menu, +Add Actor Menu, Project/File Menu)
        panel_input_blocked = false;

        // 6A. Content Browser Right-Click Context Menu
        if (cb_ctx_menu_open_) {
            const bool has_target = !cb_ctx_target_rel_.empty();
            std::filesystem::path abs_t{};
            bool is_dir = false;
            nova::editor::AssetType at = nova::editor::AssetType::Other;
            if (has_target) {
                abs_t = asset_vfs_.root() / std::filesystem::path(cb_ctx_target_rel_);
                std::error_code ec_t;
                is_dir = std::filesystem::is_directory(abs_t, ec_t);
                at = nova::editor::classify_asset_path(abs_t, is_dir);
            }
            const bool is_model_t = has_target && !is_dir && at == nova::editor::AssetType::Model;
            const bool is_tex_t   = has_target && !is_dir && at == nova::editor::AssetType::Texture;
            const bool is_mat_t   = has_target && !is_dir && at == nova::editor::AssetType::Material;
            const bool is_hdri_t  = is_tex_t && renderer::is_hdri_extension(abs_t);
            const f32 mw = 218.0f * sc;
            const f32 mrow = 28.0f * sc;
            const int n_rows = has_target ? ((is_model_t || is_mat_t || (is_tex_t && !is_hdri_t)) ? 8 : 7) : 3;
            const f32 mh = static_cast<f32>(n_rows) * mrow + 12.0f * sc;
            const f32 mx0 = std::clamp(cb_ctx_menu_pos_.x, 8.0f * sc, W - mw - 8.0f * sc);
            const f32 my0 = std::clamp(cb_ctx_menu_pos_.y, 8.0f * sc, H - mh - 8.0f * sc);
            uictx.panel_frame(mx0, my0, mw, mh, true);
            f32 cy_m = my0 + 6.0f * sc;
            auto ctx_item = [&](std::string_view lbl, renderer::UiIcon ic, const Vec4& tint) -> bool {
                const bool hov = mx >= mx0 + 4.0f * sc && mx <= mx0 + mw - 4.0f * sc && my >= cy_m && my <= cy_m + mrow;
                if (hov) ui.rect_rounded(mx0 + 4.0f * sc, cy_m, mw - 8.0f * sc, mrow, 6.0f * sc, col_selected);
                ui.icon(ic, mx0 + 18.0f * sc, cy_m + mrow * 0.5f, 13.0f * sc, hov ? col_text : tint);
                ui.text(mx0 + 32.0f * sc, cy_m + (mrow - 12.5f * sc) * 0.5f, lbl, theme.font_body * sc, hov ? col_text : col_muted);
                cy_m += mrow;
                return hov && lmb_press;
            };
            bool handled = false;
            if (has_target) {
                const char* open_lbl = is_dir ? "Open Folder"
                                     : (is_hdri_t                              ? "Set as 360 HDRI Sky"
                                     : (at == nova::editor::AssetType::Prefab   ? "Spawn Smart Actor"
                                     : (at == nova::editor::AssetType::Model    ? "Spawn in 3D Scene"
                                     : (at == nova::editor::AssetType::Material ? "Apply to Selected"
                                     : (at == nova::editor::AssetType::Texture  ? "Apply to Selected"
                                     : (at == nova::editor::AssetType::Audio    ? "Play Audio" : "Open"))))));
                if (ctx_item(open_lbl, is_hdri_t ? renderer::UiIcon::Sun : renderer::UiIcon::Play, col_accent)) {
                    if (is_dir) cb_navigate_to(cb_ctx_target_rel_, true);
                    else if (is_hdri_t) (void)load_hdri_file(abs_t, world, true);
                    else if (at == nova::editor::AssetType::Prefab) {
                        const Vec3 cf = math::normalize(cam.target - cam.position);
                        Vec3 sp = cam.position + cf * 4.2f;
                        sp.y = ground_height_at(sp.x, sp.z);
                        (void)spawn_smart_actor_from_file(abs_t, sp, 0.0f, world);
                    }
                    else if (at == nova::editor::AssetType::Model) spawn_model_files({abs_t});
                    else if (at == nova::editor::AssetType::Material) (void)apply_material_asset_to_entity(abs_t, selected, world);
                    else if (at == nova::editor::AssetType::Texture) (void)apply_texture_file_to_entity(abs_t, selected, world);
                    else if (at == nova::editor::AssetType::Audio) audition_audio_file(abs_t);
                    else if (at == nova::editor::AssetType::Scene) (void)load_scene_json(abs_t, world);
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && is_mat_t && ctx_item("Edit in Material Graph...", renderer::UiIcon::Material, theme.domain_camera)) {
                    open_material_graph_file(abs_t);
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && is_tex_t && !is_hdri_t && ctx_item("Set as 360 HDRI Sky", renderer::UiIcon::Sun, col_amber)) {
                    (void)load_hdri_file(abs_t, world, true);
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && is_model_t && ctx_item("NOVA RigForge...", renderer::UiIcon::Build, theme.domain_physics)) {
                    open_auto_rig_for_model(abs_t, world);
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && ctx_item("Rename  [F2]", renderer::UiIcon::Rename, col_muted)) {
                    cb_renaming_rel_ = cb_ctx_target_rel_;
                    cb_rename_buf_ = std::filesystem::path(cb_ctx_target_rel_).filename().string();
                    focused_text_id = 9202u;
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && ctx_item("Duplicate", renderer::UiIcon::Layers, col_muted)) {
                    const std::string dup = asset_vfs_.duplicate_entry(cb_ctx_target_rel_);
                    if (!dup.empty()) { cb_selected_rel_ = dup; toast("Duplicated asset"); }
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && ctx_item("New Folder", renderer::UiIcon::FolderPlus, col_amber)) {
                    const std::string created = asset_vfs_.create_folder(cb_current_folder_, "New Folder");
                    if (!created.empty()) { cb_selected_rel_ = created; cb_renaming_rel_ = created; cb_rename_buf_ = std::filesystem::path(created).filename().string(); focused_text_id = 9202u; }
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && ctx_item("Import Assets...", renderer::UiIcon::Import, col_accent)) {
                    const auto files = open_any_assets_dialog();
                    if (!files.empty()) (void)asset_vfs_.import_files_into(cb_current_folder_, files, false);
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && ctx_item("Reveal in Explorer", renderer::UiIcon::Folder, col_amber)) {
                    asset_vfs_.reveal_in_explorer(cb_ctx_target_rel_);
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && ctx_item("Delete  [Del]", renderer::UiIcon::Trash, col_danger)) {
                    if (asset_vfs_.delete_entry(cb_ctx_target_rel_, true)) {
                        if (cb_selected_rel_ == cb_ctx_target_rel_) cb_selected_rel_.clear();
                        toast("Moved to Recycle Bin");
                    }
                    cb_ctx_menu_open_ = false; handled = true;
                }
            } else {
                if (ctx_item("New Folder", renderer::UiIcon::FolderPlus, col_amber)) {
                    const std::string created = asset_vfs_.create_folder(cb_current_folder_, "New Folder");
                    if (!created.empty()) { cb_selected_rel_ = created; cb_renaming_rel_ = created; cb_rename_buf_ = std::filesystem::path(created).filename().string(); focused_text_id = 9202u; }
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && ctx_item("New Material", renderer::UiIcon::Material, col_accent)) {
                    const std::string m = asset_vfs_.create_material_asset(cb_current_folder_, "New_Material");
                    if (!m.empty()) { cb_selected_rel_ = m; toast("Created material: " + m); }
                    cb_ctx_menu_open_ = false; handled = true;
                }
                if (!handled && ctx_item("Import Assets Here...", renderer::UiIcon::Import, col_green)) {
                    const auto files = open_any_assets_dialog();
                    if (!files.empty()) (void)asset_vfs_.import_files_into(cb_current_folder_, files, false);
                    cb_ctx_menu_open_ = false; handled = true;
                }
            }
            const bool inside_ctx = (mx >= mx0 && mx <= mx0 + mw && my >= my0 && my <= my0 + mh);
            if (!handled && (lmb_press || input.was_pressed(platform::Key::Escape)) && !inside_ctx) {
                cb_ctx_menu_open_ = false;
            }
        }

        // 6B. Scene Hierarchy [+] / Shift+A Quick-Add Actor Popover
        if (show_add_menu_) {
            struct AddMenuEntry {
                const char* label;
                Vec4 dot_color;
                std::function<void()> action;
            };
            const Vec3 fwd_a = math::normalize(cam.target - cam.position);
            auto drop_poly = [&](const char* nm, renderer::PolyMesh pm, f32 lift) {
                Vec3 pp = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 6.0f;
                pp.y = ground_height_at(pp.x, pp.z);
                const int idx = spawn_editable_poly(world, nm, std::move(pm), {pp.x, pp.y + lift, pp.z}, true);
                if (idx >= 0) select_single(idx);
            };
            const std::array<AddMenuEntry, 22> add_entries{{
                {"Cube",                       col_accent,                  [&]{ drop_poly("Cube", renderer::PolyMesh::make_box(1.0f, 1.0f, 1.0f), 0.5f); }},
                {"Cylinder",                   col_accent,                  [&]{ drop_poly("Cylinder", renderer::PolyMesh::make_cylinder(32, 0.5f, 1.0f), 0.5f); }},
                {"Sphere",                     col_accent,                  [&]{ drop_poly("Sphere", renderer::PolyMesh::make_sphere(32, 16, 0.5f), 0.5f); }},
                {"Cone",                       col_accent,                  [&]{ drop_poly("Cone", renderer::PolyMesh::make_cone(32, 0.5f, 1.0f), 0.5f); }},
                {"Torus",                      col_accent,                  [&]{ drop_poly("Torus", renderer::PolyMesh::make_torus(32, 16, 0.5f, 0.15f), 0.15f); }},
                {"Plane",                      col_accent,                  [&]{ drop_poly("Plane", renderer::PolyMesh::make_plane(2.0f, 2.0f), 0.02f); }},
                {"Collision Surface (Solid)",  col_green,                   [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 6.0f; p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) + 0.02f : 0.0f; spawn_collision_surface(world, p); }},
                {"Particle Emitter (Kinetic)", {0.44f, 0.52f, 1.00f, 1.0f}, [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 5.0f; p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) : 0.0f; spawn_particle_emitter_pro(world, p); }},
                {"Rigid Body Pour Emitter",    {0.18f, 0.92f, 1.00f, 1.0f}, [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 5.0f; p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) : 0.0f; spawn_rigid_emitter(world, p); }},
                {"Disintegration FX (Logo)",   {0.46f, 0.86f, 1.00f, 1.0f}, [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 5.0f; p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) : 0.0f; spawn_disintegrator(world, p, "NOVA"); }},
                {"Grid Material Box (1x1x1m)", {0.96f, 0.46f, 0.10f, 1.0f}, [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 3.8f; p.y = ground_height_at(p.x, p.z); spawn_grid_box(world, p, grid_box_studio_.cfg); }},
                {"Ground Plane",               col_accent,                  [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 6.0f; p.y = ground_height_at(p.x, p.z) + 0.02f; spawn_plane(world, p); }},
                {"Sculptable Terrain (Pro)",   col_green,                   [&]{ spawn_terrain(world, {0.0f, -0.35f, -10.0f}, 18.0f, 0.032f, 42.0f + static_cast<f32>(entities.size()) * 7.0f, true); }},
                {"Point Light",                col_amber,                   [&]{ Vec3 p = cam.position + fwd_a * 5.0f; p.y = std::max(p.y, ground_height_at(p.x, p.z) + 1.8f); spawn_point_light(world, p); }},
                {"AquaRT Water Surface",       col_accent,                  [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 7.5f; p.y = ground_height_at(p.x, p.z) + 0.06f; spawn_water(world, p); }},
                {"Verlet Cloth Banner",        theme.domain_render,         [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 4.8f; p.y = ground_height_at(p.x, p.z) + 1.85f; spawn_cloth(world, p); }},
                {"Apex 4-Layer Tiled Wall",    col_amber,                   [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 5.2f; p.y = ground_height_at(p.x, p.z); spawn_destructible_wall(world, p); }},
                {"ROSE De mai Bottle (Live)",  {0.96f, 0.24f, 0.56f, 1.0f}, [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 2.2f; p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) + 0.01f : 0.0f; spawn_rose_de_mai_bottle(world, p); }},
                {"Glass Bottle (Liquid Sim)",  col_accent,                  [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 1.2f; p.y = ground_height_at(p.x, p.z) + 0.02f; spawn_glass_bottle(world, p); }},
                {"District Strike Tower",      col_danger,                  [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 14.0f; p.y = ground_height_at(p.x, p.z); spawn_destructible_block(world, p); }},
                {"Cinema Camera Actor",        theme.domain_camera,         [&]{ const Vec3 p = cam.position + fwd_a * 4.5f; spawn_cine_camera(world, p, {math::degrees(std::asin(std::clamp(fwd_a.y, -0.98f, 0.98f))), math::degrees(std::atan2(-fwd_a.x, -fwd_a.z)), 0.0f}); }},
                {"Player Spawn Pawn",          col_green,                   [&]{ Vec3 p = cam.position + Vec3{fwd_a.x, 0, fwd_a.z} * 4.5f; spawn_player_pawn(world, p, math::degrees(std::atan2(-fwd_a.x, -fwd_a.z))); }},
            }};

            const f32 aw = 236.0f * sc;
            const f32 arow = 27.0f * sc;
            const f32 ah = static_cast<f32>(add_entries.size()) * arow + 12.0f * sc;
            const f32 ax0 = std::clamp(add_menu_pos_.x, 8.0f * sc, std::max(8.0f * sc, W - aw - 8.0f * sc));
            const f32 ay0 = std::clamp(add_menu_pos_.y, 8.0f * sc, std::max(8.0f * sc, H - ah - 8.0f * sc));
            uictx.panel_frame(ax0, ay0, aw, ah, true);
            f32 ay = ay0 + 6.0f * sc;
            bool h_add = false;
            for (const auto& entry : add_entries) {
                const bool hov = mx >= ax0 + 4.0f * sc && mx <= ax0 + aw - 4.0f * sc && my >= ay && my <= ay + arow;
                if (hov) ui.rect_rounded(ax0 + 4.0f * sc, ay, aw - 8.0f * sc, arow, 6.0f * sc, col_selected);
                ui.circle_filled(ax0 + 16.0f * sc, ay + arow * 0.5f, 3.5f * sc, entry.dot_color, 10);
                ui.text(ax0 + 28.0f * sc, ay + (arow - 12.5f * sc) * 0.5f, entry.label, theme.font_body * sc, hov ? col_text : col_muted);
                ay += arow;
                if (!h_add && !add_menu_opened_this_frame_ && hov && lmb_press) {
                    entry.action();
                    show_add_menu_ = false;
                    h_add = true;
                }
            }
            const bool inside_add = (mx >= ax0 && mx <= ax0 + aw && my >= ay0 && my <= ay0 + ah);
            if (inside_add) pointer_over_ui_ = true;
            if (!add_menu_opened_this_frame_ && !h_add && (lmb_press || input.was_pressed(platform::Key::Escape)) && !inside_add) {
                show_add_menu_ = false;
            }
            add_menu_opened_this_frame_ = false;
        }

        // 6C. SMART TAG DROPDOWN POPOVER (Smart Actor Tag + Presets + Live Scene Custom Tags!)
        if (show_tag_dropdown_ && selected >= 0 && selected < static_cast<int>(entities.size())) {
            struct SmartTagOption {
                std::string tag;
                std::string label;
                Vec4 dot;
                bool enable_smart = false;
            };
            std::vector<SmartTagOption> opts;
            opts.reserve(24);
            opts.push_back({"Smart",        "Smart  (Enable Smart Actor)", {0.22f, 0.96f, 0.90f, 1.0f}, true});
            opts.push_back({"Default",      "Default",                     col_muted,                   false});
            opts.push_back({"Player",       "Player",                      col_green,                   false});
            opts.push_back({"Enemy",        "Enemy",                       col_danger,                  false});
            opts.push_back({"NPC",          "NPC / Character",             {0.36f, 0.88f, 0.62f, 1.0f}, false});
            opts.push_back({"Interactive",  "Interactive",                 col_accent,                  false});
            opts.push_back({"Destructible", "Destructible",                col_amber,                   false});
            opts.push_back({"SandFX",       "SandFX / Disintegrate",       {0.94f, 0.72f, 0.36f, 1.0f}, false});
            opts.push_back({"Emitter",      "Particle / Kinetic Emitter",  {0.44f, 0.52f, 1.00f, 1.0f}, false});
            opts.push_back({"Trigger",      "Trigger",                     {1.00f, 0.44f, 0.82f, 1.0f}, false});
            opts.push_back({"Prop",         "Prop",                        col_accent,                  false});
            opts.push_back({"Environment",  "Environment",                 col_muted,                   false});
            opts.push_back({"Pickup",       "Pickup",                      col_green,                   false});
            opts.push_back({"FX",           "FX",                          {0.18f, 0.92f, 1.00f, 1.0f}, false});

            // Auto-discover any custom tags currently used by entities in the scene!
            for (const auto& oe : entities) {
                if (oe.tag.empty()) continue;
                bool exists = false;
                for (const auto& ex : opts) {
                    if (ex.tag == oe.tag) { exists = true; break; }
                }
                if (!exists && opts.size() < 22u) {
                    opts.push_back({oe.tag, oe.tag + "  (Scene)", col_amber, false});
                }
            }

            auto& ent = entities[static_cast<usize>(selected)];
            const f32 tw = std::max(210.0f * sc, tag_dropdown_w_);
            const f32 trow = 24.0f * sc;
            const f32 th = 22.0f * sc + static_cast<f32>(opts.size()) * trow + 8.0f * sc;
            const f32 tx0 = std::clamp(tag_dropdown_pos_.x, 8.0f * sc, std::max(8.0f * sc, W - tw - 8.0f * sc));
            const f32 ty0 = std::clamp(tag_dropdown_pos_.y, 8.0f * sc, std::max(8.0f * sc, H - th - 8.0f * sc));
            uictx.panel_frame(tx0, ty0, tw, th, true);
            ui.text(tx0 + 10.0f * sc, ty0 + 5.0f * sc, "SMART TAGS  (Pick from List)", theme.font_caption * sc, {0.22f, 0.96f, 0.90f, 1.0f});
            f32 ty = ty0 + 22.0f * sc;
            bool picked_tag = false;
            for (const auto& opt : opts) {
                const bool is_cur = (ent.tag == opt.tag);
                const bool hov = mx >= tx0 + 4.0f * sc && mx <= tx0 + tw - 4.0f * sc && my >= ty && my <= ty + trow;
                if (hov || is_cur) {
                    ui.rect_rounded(tx0 + 4.0f * sc, ty, tw - 8.0f * sc, trow, 5.0f * sc,
                                    hov ? col_selected : Vec4{0.14f, 0.22f, 0.30f, 0.65f});
                }
                ui.circle_filled(tx0 + 15.0f * sc, ty + trow * 0.5f, 3.5f * sc, opt.dot, 10);
                ui.text(tx0 + 26.0f * sc, ty + (trow - theme.font_caption * sc) * 0.5f, opt.label,
                        theme.font_caption * sc, (hov || is_cur) ? col_text : col_muted);
                if (!picked_tag && !tag_dropdown_opened_this_frame_ && hov && lmb_press) {
                    ent.tag = opt.tag;
                    if (opt.enable_smart) {
                        ent.smart->enabled = true;
                        comp_smart_guid_ = ensure_entity_guid(ent);
                    }
                    for (int mi : multi_selected_) {
                        if (mi >= 0 && mi < static_cast<int>(entities.size())) {
                            entities[static_cast<usize>(mi)].tag = opt.tag;
                            if (opt.enable_smart) entities[static_cast<usize>(mi)].smart->enabled = true;
                        }
                    }
                    scene_dirty = true;
                    toast(opt.enable_smart ? ("Smart Tag + Smart Actor ENABLED on " + ent.name) : ("Tag -> " + opt.tag));
                    show_tag_dropdown_ = false;
                    picked_tag = true;
                }
                ty += trow;
            }
            const bool inside_t = (mx >= tx0 && mx <= tx0 + tw && my >= ty0 && my <= ty0 + th);
            if (inside_t) pointer_over_ui_ = true;
            if (!tag_dropdown_opened_this_frame_ && !picked_tag && (lmb_press || input.was_pressed(platform::Key::Escape)) && !inside_t) {
                show_tag_dropdown_ = false;
            }
            tag_dropdown_opened_this_frame_ = false;
        }

        // 6D. LAYER DROPDOWN POPOVER
        if (show_layer_dropdown_ && selected >= 0 && selected < static_cast<int>(entities.size())) {
            static constexpr std::array<const char*, 6> kLayerOpts = {"Default", "Static", "Dynamic", "Water", "UI", "NoCollide"};
            auto& ent = entities[static_cast<usize>(selected)];
            const f32 lay_w = std::max(144.0f * sc, layer_dropdown_w_);
            const f32 lrow = 24.0f * sc;
            const f32 lay_h = static_cast<f32>(kLayerOpts.size()) * lrow + 10.0f * sc;
            const f32 lx0 = std::clamp(layer_dropdown_pos_.x, 8.0f * sc, std::max(8.0f * sc, W - lay_w - 8.0f * sc));
            const f32 ly0 = std::clamp(layer_dropdown_pos_.y, 8.0f * sc, std::max(8.0f * sc, H - lay_h - 8.0f * sc));
            uictx.panel_frame(lx0, ly0, lay_w, lay_h, true);
            f32 lay_y = ly0 + 5.0f * sc;
            bool picked_l = false;
            for (const char* lname : kLayerOpts) {
                const bool is_cur = (ent.layer == lname);
                const bool hov = mx >= lx0 + 4.0f * sc && mx <= lx0 + lay_w - 4.0f * sc && my >= lay_y && my <= lay_y + lrow;
                if (hov || is_cur) {
                    ui.rect_rounded(lx0 + 4.0f * sc, lay_y, lay_w - 8.0f * sc, lrow, 5.0f * sc,
                                    hov ? col_selected : Vec4{0.14f, 0.22f, 0.30f, 0.65f});
                }
                ui.text(lx0 + 12.0f * sc, lay_y + (lrow - theme.font_caption * sc) * 0.5f, lname,
                        theme.font_caption * sc, (hov || is_cur) ? col_text : col_muted);
                if (!picked_l && !layer_dropdown_opened_this_frame_ && hov && lmb_press) {
                    ent.layer = lname;
                    for (int mi : multi_selected_) {
                        if (mi >= 0 && mi < static_cast<int>(entities.size())) entities[static_cast<usize>(mi)].layer = lname;
                    }
                    scene_dirty = true;
                    show_layer_dropdown_ = false;
                    picked_l = true;
                }
                lay_y += lrow;
            }
            const bool inside_l = (mx >= lx0 && mx <= lx0 + lay_w && my >= ly0 && my <= ly0 + lay_h);
            if (inside_l) pointer_over_ui_ = true;
            if (!layer_dropdown_opened_this_frame_ && !picked_l && (lmb_press || input.was_pressed(platform::Key::Escape)) && !inside_l) {
                show_layer_dropdown_ = false;
            }
            layer_dropdown_opened_this_frame_ = false;
        }


