        // ============================================================ NOVA STUDIO 1.0 — CONTENT BROWSER (BOTTOM DOCK)
        // Shared theme panel, border, selection, and card tokens keep the dock aligned with Studio.
        //   Zero main-thread disk I/O (reads lock-free immutable AssetSnapshot + time-sliced LRU ThumbnailCache!)
        if (!viewport_maximized && workspace_mode_ == 2) {
            // Animation workspace: the Timeline replaces the Content Browser in the bottom dock.
            const f32 tl_x = nav_rail_w + gap;
            const f32 tl_w = std::max(320.0f * sc, W - nav_rail_w - right_w - gap * (right_panel_open ? 3.0f : 2.0f));
            const f32 tl_y = H - status_h - cb_h - gap;
            cb_rect_ = {tl_x, tl_y, tl_w, cb_h};
            draw_anim_timeline(ui, input, tl_x, tl_y, tl_w, cb_h, sc, mx, my, lmb_down, ui_lmb_press, panel_input_blocked);
        }
        if (!viewport_maximized && workspace_mode_ != 2) {
            const f32 cb_x = nav_rail_w + gap;
            const f32 cb_w = std::max(320.0f * sc, W - nav_rail_w - right_w - gap * (right_panel_open ? 3.0f : 2.0f));
            const f32 cb_y = H - status_h - cb_h - gap;
            cb_rect_ = {cb_x, cb_y, cb_w, cb_h};

            // Outer Content Browser panel frame.
            ui.rect_rounded(cb_x, cb_y, cb_w, cb_h, theme.radius_lg * sc, col_panel, col_border, 1.0f * sc);

            // Header Tab Bar (34px): [Content Browser +]  [Output Log]  |  Breadcrumbs  |  Collapse
            const f32 cbh_h = 34.0f * sc;
            ui.rect(cb_x + 1.0f * sc, cb_y + cbh_h - 1.0f * sc, cb_w - 2.0f * sc, 1.0f * sc, col_border);

            const f32 tab_x = cb_x + 8.0f * sc;
            const f32 tab_y = cb_y + 4.0f * sc;
            const f32 tab_h = 26.0f * sc;
            const f32 tab_w = 152.0f * sc;
            const bool cb_tab_on = !show_output_log;
            const bool hov_cb_tab = !panel_input_blocked && (mx >= tab_x && mx <= tab_x + tab_w - 24.0f * sc && my >= tab_y && my <= tab_y + tab_h);
            if (cb_tab_on) ui.rect_rounded(tab_x, tab_y, tab_w, tab_h, 7.0f * sc, col_selected);
            else if (hov_cb_tab) ui.rect_rounded(tab_x, tab_y, tab_w, tab_h, 7.0f * sc, col_card);
            ui.icon(renderer::UiIcon::Folder, tab_x + 14.0f * sc, tab_y + tab_h * 0.5f, 14.0f * sc, cb_tab_on ? col_text : col_muted);
            ui.text(tab_x + 26.0f * sc, uictx.text_y(tab_y, tab_h, 13.0f * sc), "Content Browser", 13.0f * sc, cb_tab_on ? col_text : col_muted);
            if (hov_cb_tab && lmb_press) { show_output_log = false; content_browser_open = true; }

            // Quick "+" Create Folder button inside Content Browser tab
            const f32 plus_x = tab_x + tab_w - 22.0f * sc;
            const bool hov_cb_plus = !panel_input_blocked &&
                                     (mx >= plus_x && mx <= plus_x + 18.0f * sc && my >= tab_y + 3.0f * sc && my <= tab_y + tab_h - 3.0f * sc);
            if (hov_cb_plus) {
                ui.rect_rounded(plus_x, tab_y + 3.0f * sc, 18.0f * sc, tab_h - 6.0f * sc, 5.0f * sc, col_card_hi);
                uictx.set_tooltip("New Folder in current directory");
            }
            ui.icon(renderer::UiIcon::Plus, plus_x + 9.0f * sc, tab_y + tab_h * 0.5f, 11.0f * sc, hov_cb_plus ? col_text : col_muted);
            if (hov_cb_plus && lmb_press) {
                content_browser_open = true;
                show_output_log = false;
                const std::string created = asset_vfs_.create_folder(cb_current_folder_, "New Folder");
                if (!created.empty()) {
                    cb_selected_rel_ = created;
                    cb_renaming_rel_ = created;
                    cb_rename_buf_ = std::filesystem::path(created).filename().string();
                    focused_text_id = 9202u;
                    toast("Created folder: " + created);
                }
            }

            // [Output Log] Second Dock Tab (with live error/warn indicator dot!)
            const f32 log_tab_x = tab_x + tab_w + 6.0f * sc;
            const f32 log_tab_w = 104.0f * sc;
            const bool hov_log_tab = !panel_input_blocked && (mx >= log_tab_x && mx <= log_tab_x + log_tab_w && my >= tab_y && my <= tab_y + tab_h);
            if (show_output_log) ui.rect_rounded(log_tab_x, tab_y, log_tab_w, tab_h, 7.0f * sc, col_selected);
            else if (hov_log_tab) ui.rect_rounded(log_tab_x, tab_y, log_tab_w, tab_h, 7.0f * sc, col_card);
            const u32 l_err = log_buf_.error_count(), l_wrn = log_buf_.warn_count();
            const Vec4 l_dot = l_err > 0 ? col_danger : (l_wrn > 0 ? col_amber : col_green);
            ui.circle_filled(log_tab_x + 12.0f * sc, tab_y + tab_h * 0.5f, 3.2f * sc, l_dot, 10);
            ui.text(log_tab_x + 21.0f * sc, uictx.text_y(tab_y, tab_h, 12.5f * sc), "Output Log", 12.5f * sc,
                    show_output_log ? col_text : (hov_log_tab ? col_text : col_muted));
            if (hov_log_tab && lmb_press) { show_output_log = true; content_browser_open = true; }

            // Clickable Breadcrumbs (Assets > Environment > Rocks) — shown when Content Browser tab is active
            const auto snap = asset_vfs_.snapshot();
            if (!show_output_log) {
                f32 bc_x = log_tab_x + log_tab_w + 12.0f * sc;
                const f32 bc_max_x = cb_x + cb_w - 130.0f * sc;
                auto draw_crumb = [&](std::string_view lbl, const std::string& target_rel, bool is_last) {
                    const f32 fs = 12.0f * sc;
                    const f32 tw = ui.measure_text(lbl, fs) + 12.0f * sc;
                    if (bc_x + tw > bc_max_x) return;
                    const bool hov = !panel_input_blocked &&
                                     (mx >= bc_x && mx <= bc_x + tw && my >= tab_y && my <= tab_y + tab_h);
                    if (hov && !is_last) {
                        ui.rect_rounded(bc_x, tab_y + 2.0f * sc, tw, tab_h - 4.0f * sc, 5.0f * sc, col_card);
                    }
                    ui.text(bc_x + 6.0f * sc, uictx.text_y(tab_y, tab_h, fs), lbl, fs,
                            is_last ? col_text : (hov ? col_accent : col_muted));
                    if (hov && lmb_press && !is_last) {
                        cb_navigate_to(target_rel, true);
                    }
                    bc_x += tw;
                    if (!is_last && bc_x + 12.0f * sc < bc_max_x) {
                        ui.icon(renderer::UiIcon::ChevronRight, bc_x + 5.0f * sc, tab_y + tab_h * 0.5f, 9.0f * sc, col_muted);
                        bc_x += 10.0f * sc;
                    }
                };

                const std::string root_lbl = snap ? snap->root_label : std::string("Assets");
                if (cb_current_folder_.empty()) {
                    draw_crumb(root_lbl, "", true);
                } else {
                    draw_crumb(root_lbl, "", false);
                    std::string accum;
                    usize start = 0;
                    while (start < cb_current_folder_.size()) {
                        const usize slash = cb_current_folder_.find('/', start);
                        const bool last = (slash == std::string::npos);
                        const std::string seg = last ? cb_current_folder_.substr(start)
                                                     : cb_current_folder_.substr(start, slash - start);
                        accum = accum.empty() ? seg : (accum + "/" + seg);
                        draw_crumb(seg, accum, last);
                        if (last) break;
                        start = slash + 1;
                    }
                }
            }

            // Right-side Dock Collapse/Expand button + Asset count badge
            {
                const f32 dock_btn_x = cb_x + cb_w - 32.0f * sc;
                const bool hov_dock = !panel_input_blocked &&
                                      (mx >= dock_btn_x && mx <= dock_btn_x + 24.0f * sc && my >= tab_y + 1.0f * sc && my <= tab_y + tab_h - 1.0f * sc);
                if (hov_dock) {
                    ui.rect_rounded(dock_btn_x, tab_y + 1.0f * sc, 24.0f * sc, tab_h - 2.0f * sc, 6.0f * sc, col_card);
                    uictx.set_tooltip(content_browser_open ? "Collapse Content Browser [Ctrl+Space]" : "Expand Content Browser [Ctrl+Space]");
                }
                ui.icon(content_browser_open ? renderer::UiIcon::ChevronDown : renderer::UiIcon::Expand,
                        dock_btn_x + 12.0f * sc, tab_y + tab_h * 0.5f, 12.0f * sc, hov_dock ? col_text : col_muted);
                if (hov_dock && lmb_press) {
                    content_browser_open = !content_browser_open;
                }
            }

            if (content_browser_open && show_output_log) {
                // ---- LIVE ENGINE OUTPUT LOG VIEW (Virtualized, Filterable, Searchable!)
                const f32 body_x = cb_x + 8.0f * sc;
                const f32 body_y = cb_y + cbh_h + 6.0f * sc;
                const f32 body_w = cb_w - 16.0f * sc;
                const f32 body_h = std::max(40.0f * sc, cb_h - cbh_h - 14.0f * sc);
                ui.rect_rounded(body_x, body_y, body_w, body_h, 8.0f * sc, col_well, col_border, 1.0f * sc);

                const f32 lt_y = body_y + 6.0f * sc;
                const f32 lt_h = 26.0f * sc;
                f32 lx_f = body_x + 8.0f * sc;
                auto log_fbtn = [&](std::string_view lbl, int lvl, const Vec4& acc) {
                    const f32 fw = ui.measure_text(lbl, 11.5f * sc) + 18.0f * sc;
                    if (btn(lx_f, lt_y, fw, lt_h, lbl, log_filter_level_ == lvl, acc, 11.5f)) {
                        log_filter_level_ = lvl;
                        log_scroll_ = 0.0f;
                    }
                    lx_f += fw + 6.0f * sc;
                };
                log_fbtn("All", 0, col_accent);
                log_fbtn("Info", 1, col_accent);
                log_fbtn(std::format("Warn ({})", l_wrn), 2, col_amber);
                log_fbtn(std::format("Error ({})", l_err), 3, col_danger);

                const f32 clr_w = 64.0f * sc;
                const f32 clr_x = body_x + body_w - clr_w - 8.0f * sc;
                if (btn(clr_x, lt_y, clr_w, lt_h, "Clear", false, col_muted, 11.5f)) {
                    log_buf_.clear();
                    log_scroll_ = 0.0f;
                }
                const f32 lsw = std::clamp(clr_x - lx_f - 12.0f * sc, 100.0f * sc, 260.0f * sc);
                if (clr_x - lsw - 8.0f * sc >= lx_f) {
                    (void)uictx.text_input_box(9205u, clr_x - lsw - 8.0f * sc, lt_y, lsw, lt_h, log_search_,
                                               "Filter output log...", input, focused_text_id, true, nullptr, ui_time_sec_);
                }

                log_buf_.copy_filtered(log_view_cache_, log_filter_level_, log_search_);
                const f32 list_x = body_x + 8.0f * sc;
                const f32 list_y = lt_y + lt_h + 6.0f * sc;
                const f32 list_w = body_w - 16.0f * sc;
                const f32 list_h = std::max(20.0f * sc, (body_y + body_h - 6.0f * sc) - list_y);
                const bool over_log_list = !panel_input_blocked &&
                                           (mx >= list_x && mx <= list_x + list_w && my >= list_y && my <= list_y + list_h);
                if (over_log_list && !rmb && std::abs(input.wheel_delta()) > 0.01f) {
                    log_scroll_ = std::max(0.0f, log_scroll_ - input.wheel_delta() * 38.0f * sc);
                }
                const f32 lrh = 20.0f * sc;
                const f32 ltotal = static_cast<f32>(log_view_cache_.size()) * lrh;
                log_scroll_ = std::clamp(log_scroll_, 0.0f, std::max(0.0f, ltotal - list_h + 6.0f * sc));

                ui.push_clip(list_x, list_y, list_w, list_h);
                if (log_view_cache_.empty()) {
                    ui.text(list_x + 6.0f * sc, list_y + 8.0f * sc, "No log entries matching filter.", 12.0f * sc, col_muted);
                } else {
                    const usize n_tot = log_view_cache_.size();
                    const usize first_r = static_cast<usize>(std::max(0.0f, std::floor(log_scroll_ / lrh)));
                    const usize last_r  = std::min(n_tot, first_r + static_cast<usize>(std::ceil(list_h / lrh)) + 2u);
                    for (usize r = first_r; r < last_r; ++r) {
                        // Show newest logs first (top of list) for immediate artist feedback!
                        const auto& le = log_view_cache_[n_tot - 1u - r];
                        const f32 ry = list_y + static_cast<f32>(r) * lrh - log_scroll_;
                        const Vec4 lc = le.level >= nova::log::Level::Error ? col_danger
                                      : (le.level == nova::log::Level::Warn ? col_amber : col_text);
                        const std::string line = std::format("[{}] [{}] {}", le.timestamp, le.channel, le.message);
                        ui.text(list_x + 4.0f * sc, ry + 3.0f * sc,
                                renderer::ui_fit_label(ui, line, 11.5f * sc, list_w - 8.0f * sc), 11.5f * sc, lc);
                    }
                }
                ui.pop_clip();
            } else if (content_browser_open && snap) {
                const f32 body_x = cb_x + 8.0f * sc;
                const f32 body_y = cb_y + cbh_h + 6.0f * sc;
                const f32 body_w = cb_w - 16.0f * sc;
                const f32 body_h = std::max(40.0f * sc, cb_h - cbh_h - 14.0f * sc);
                const f32 pane_gap = 10.0f * sc;
                const f32 tree_w = std::min(248.0f * sc, body_w * 0.28f);
                const f32 assets_x = body_x + tree_w + pane_gap;
                const f32 assets_w = std::max(120.0f * sc, body_w - tree_w - pane_gap);

                // ---- LEFT PANE: FOLDER TREE (.ftree)
                ui.rect_rounded(body_x, body_y, tree_w, body_h, 8.0f * sc, col_panel, col_border, 1.0f * sc);
                const bool over_ftree = !panel_input_blocked &&
                                        (mx >= body_x && mx <= body_x + tree_w && my >= body_y && my <= body_y + body_h);
                if (over_ftree && !rmb && std::abs(input.wheel_delta()) > 0.01f) {
                    cb_tree_scroll_ = std::max(0.0f, cb_tree_scroll_ - input.wheel_delta() * 36.0f * sc);
                }

                // Flatten visible folder tree rows (O(folders), zero allocations!)
                struct FlatFolderRow { u32 node_idx; };
                std::vector<FlatFolderRow> flat_tree;
                flat_tree.reserve(snap->folders.size() + 1);
                auto walk_tree = [&](auto&& self, u32 idx) -> void {
                    if (idx >= snap->folders.size()) return;
                    flat_tree.push_back({idx});
                    const auto& fn = snap->folders[idx];
                    if (cb_collapsed_folders_.contains(fn.rel_path)) return;
                    for (u32 ch : fn.children) self(self, ch);
                };
                walk_tree(walk_tree, 0u);

                const f32 frow_h = 25.0f * sc;
                const f32 tree_pad = 6.0f * sc;
                const f32 tree_inner_h = body_h - tree_pad * 2.0f;
                const f32 max_tscroll = std::max(0.0f, static_cast<f32>(flat_tree.size() + 1) * frow_h - tree_inner_h + 6.0f * sc);
                cb_tree_scroll_ = std::clamp(cb_tree_scroll_, 0.0f, max_tscroll);

                ui.push_clip(body_x + 2.0f * sc, body_y + 2.0f * sc, tree_w - 4.0f * sc, body_h - 4.0f * sc);
                f32 fty = body_y + tree_pad - cb_tree_scroll_;
                for (const auto& fr : flat_tree) {
                    const auto& fn = snap->folders[fr.node_idx];
                    if (fty + frow_h >= body_y && fty <= body_y + body_h) {
                        const f32 rx = body_x + tree_pad;
                        const f32 rw = tree_w - tree_pad * 2.0f;
                        const bool is_cur = (cb_current_folder_ == fn.rel_path);
                        const bool hov = over_ftree && (mx >= rx && mx <= rx + rw && my >= fty && my <= fty + frow_h);
                        const bool drop_hov = hov && cb_drag_.active() && cb_drag_started_ &&
                                              (cb_drag_.kind == renderer::UiDragKind::AssetFile || cb_drag_.kind == renderer::UiDragKind::AssetFolder);

                        if (drop_hov) {
                            ui.rect_rounded(rx, fty, rw, frow_h - 1.0f * sc, 6.0f * sc, renderer::ui_tint(col_selected, col_accent, 0.35f), col_accent, 1.2f * sc);
                        } else if (is_cur) {
                            ui.rect_rounded(rx, fty, rw, frow_h - 1.0f * sc, 6.0f * sc, col_selected, col_accent, 1.0f * sc);
                        } else if (hov) {
                            ui.rect_rounded(rx, fty, rw, frow_h - 1.0f * sc, 6.0f * sc, col_card_hi);
                        }

                        const f32 indent = static_cast<f32>(fn.depth) * 16.0f * sc;
                        const f32 car_x = rx + 4.0f * sc + indent;
                        const bool has_kids = !fn.children.empty();
                        const bool is_open = !cb_collapsed_folders_.contains(fn.rel_path);
                        if (has_kids) {
                            ui.icon(is_open ? renderer::UiIcon::ChevronDown : renderer::UiIcon::ChevronRight,
                                    car_x + 6.0f * sc, fty + frow_h * 0.5f, 9.5f * sc, col_muted);
                        }
                        const f32 fld_x = car_x + 15.0f * sc;
                        ui.draw_folder(fld_x, fty + (frow_h - 13.0f * sc) * 0.5f, 15.5f * sc, 13.0f * sc);

                        const f32 lbl_x = fld_x + 21.0f * sc;
                        const f32 fs = 12.5f * sc;
                        const f32 max_lw = std::max(24.0f * sc, (rx + rw - 24.0f * sc) - lbl_x);
                        ui.text(lbl_x, uictx.text_y(fty, frow_h, fs), renderer::ui_fit_label(ui, fn.name, fs, max_lw),
                                fs, is_cur ? col_text : col_muted);

                        if (fn.item_count > 0) {
                            const std::string cnt = std::to_string(fn.item_count);
                            const f32 cw = ui.measure_text(cnt, 10.5f * sc);
                            ui.text(rx + rw - cw - 6.0f * sc, uictx.text_y(fty, frow_h, 10.5f * sc), cnt, 10.5f * sc, col_muted);
                        }

                        if (hov && lmb_press) {
                            const bool hit_caret = has_kids && (mx >= car_x - 2.0f * sc && mx <= car_x + 14.0f * sc);
                            if (hit_caret) {
                                if (is_open) cb_collapsed_folders_.insert(fn.rel_path);
                                else cb_collapsed_folders_.erase(fn.rel_path);
                            } else {
                                cb_navigate_to(fn.rel_path, true);
                            }
                        }
                        // Drop asset/folder onto tree folder -> safe VFS move!
                        if (drop_hov && lmb_rel) {
                            const std::string src_rel = cb_drag_.label; // rel_path stored in drag label/path
                            if (!src_rel.empty() && asset_vfs_.move_entry(src_rel, fn.rel_path)) {
                                toast("Moved -> " + (fn.rel_path.empty() ? std::string("Assets") : fn.rel_path));
                            }
                            cb_drag_.clear();
                            cb_drag_started_ = false;
                        }
                    }
                    fty += frow_h;
                }

                // Built-in Virtual "PBR Prefabs" quick shortcut at bottom of tree
                {
                    if (fty + frow_h >= body_y && fty <= body_y + body_h) {
                        const f32 rx = body_x + tree_pad;
                        const f32 rw = tree_w - tree_pad * 2.0f;
                        const bool is_cur = (cb_current_folder_ == "__prefabs__");
                        const bool hov = over_ftree && (mx >= rx && mx <= rx + rw && my >= fty && my <= fty + frow_h);
                        if (is_cur) ui.rect_rounded(rx, fty, rw, frow_h - 1.0f * sc, 6.0f * sc, col_selected, col_accent, 1.0f * sc);
                        else if (hov) ui.rect_rounded(rx, fty, rw, frow_h - 1.0f * sc, 6.0f * sc, col_card_hi);
                        ui.icon(renderer::UiIcon::Cube, rx + 26.0f * sc, fty + frow_h * 0.5f, 13.0f * sc, col_accent);
                        ui.text(rx + 40.0f * sc, uictx.text_y(fty, frow_h, 12.5f * sc), "Built-In Prefabs", 12.5f * sc,
                                is_cur ? col_text : col_accent);
                        const std::string cnt = std::to_string(prefabs_.size());
                        const f32 cw = ui.measure_text(cnt, 10.5f * sc);
                        ui.text(rx + rw - cw - 6.0f * sc, uictx.text_y(fty, frow_h, 10.5f * sc), cnt, 10.5f * sc, col_muted);
                        if (hov && lmb_press) cb_navigate_to("__prefabs__", true);
                    }
                }
                ui.pop_clip();

                // ---- RIGHT PANE: ASSET TOOLBAR + VIRTUALIZED GRID/LIST (.assets)
                ui.rect_rounded(assets_x, body_y, assets_w, body_h, 8.0f * sc, col_panel, col_border, 1.0f * sc);

                // Asset Toolbar (.atool: 42px)
                const f32 at_y = body_y + 7.0f * sc;
                const f32 at_h = 28.0f * sc;
                f32 ax = assets_x + 10.0f * sc;

                // [<- Back] & [-> Forward]
                {
                    const bool can_back = cb_history_idx_ > 0;
                    const bool can_fwd  = (cb_history_idx_ + 1) < cb_history_.size();
                    const bool hov_b = !panel_input_blocked && can_back && (mx >= ax && mx <= ax + 26.0f * sc && my >= at_y && my <= at_y + at_h);
                    if (hov_b) { ui.rect_rounded(ax, at_y, 26.0f * sc, at_h, 6.0f * sc, col_card); uictx.set_tooltip("Back [Alt+Left]"); }
                    ui.icon(renderer::UiIcon::Back, ax + 13.0f * sc, at_y + at_h * 0.5f, 14.0f * sc,
                            can_back ? (hov_b ? col_text : col_muted) : col_disabled);
                    if (hov_b && lmb_press) cb_go_back();
                    ax += 28.0f * sc;

                    const bool hov_f = !panel_input_blocked && can_fwd && (mx >= ax && mx <= ax + 26.0f * sc && my >= at_y && my <= at_y + at_h);
                    if (hov_f) { ui.rect_rounded(ax, at_y, 26.0f * sc, at_h, 6.0f * sc, col_card); uictx.set_tooltip("Forward [Alt+Right]"); }
                    ui.icon(renderer::UiIcon::Forward, ax + 13.0f * sc, at_y + at_h * 0.5f, 14.0f * sc,
                            can_fwd ? (hov_f ? col_text : col_muted) : col_disabled);
                    if (hov_f && lmb_press) cb_go_forward();
                    ax += 32.0f * sc;
                }

                // [Import] button (.sbtn)
                {
                    const f32 iw_b = 84.0f * sc;
                    const bool hov = !panel_input_blocked && (mx >= ax && mx <= ax + iw_b && my >= at_y && my <= at_y + at_h);
                    ui.rect_rounded(ax, at_y, iw_b, at_h, 7.0f * sc, hov ? col_card_hi : col_card, col_border_hi, 1.0f * sc);
                    ui.icon(renderer::UiIcon::Import, ax + 16.0f * sc, at_y + at_h * 0.5f, 13.5f * sc, col_text);
                    ui.text(ax + 29.0f * sc, uictx.text_y(at_y, at_h, 12.5f * sc), "Import", 12.5f * sc, col_text);
                    if (hov && lmb_press) {
                        const auto files = open_any_assets_dialog();
                        if (!files.empty()) {
                            const std::string target_f = (cb_current_folder_ == "__prefabs__") ? std::string{} : cb_current_folder_;
                            const auto imported = asset_vfs_.import_files_into(target_f, files, target_f.empty());
                            if (!imported.empty()) {
                                toast(std::format("Imported {} asset(s) into {}", imported.size(),
                                                  target_f.empty() ? "Assets" : ("Assets/" + target_f)));
                            }
                        }
                    }
                    ax += iw_b + 8.0f * sc;
                }

                // [New Folder] button (.sbtn)
                {
                    const f32 nfw = 112.0f * sc;
                    const bool hov = !panel_input_blocked && (mx >= ax && mx <= ax + nfw && my >= at_y && my <= at_y + at_h);
                    ui.rect_rounded(ax, at_y, nfw, at_h, 7.0f * sc, hov ? col_card_hi : col_card, col_border_hi, 1.0f * sc);
                    ui.icon(renderer::UiIcon::FolderPlus, ax + 16.0f * sc, at_y + at_h * 0.5f, 14.0f * sc, col_amber);
                    ui.text(ax + 30.0f * sc, uictx.text_y(at_y, at_h, 12.5f * sc), "New Folder", 12.5f * sc, col_text);
                    if (hov && lmb_press) {
                        const std::string target_f = (cb_current_folder_ == "__prefabs__") ? std::string{} : cb_current_folder_;
                        if (cb_current_folder_ == "__prefabs__") cb_navigate_to("", true);
                        const std::string created = asset_vfs_.create_folder(target_f, "New Folder");
                        if (!created.empty()) {
                            cb_selected_rel_ = created;
                            cb_renaming_rel_ = created;
                            cb_rename_buf_ = std::filesystem::path(created).filename().string();
                            focused_text_id = 9202u;
                            toast("Created folder — type name & press Enter");
                        }
                    }
                    ax += nfw + 8.0f * sc;
                }

                // Right-aligned controls in .atool: [Search assets...] [Grid/List] [Thumb Size Slider]
                const f32 slider_w = 82.0f * sc;
                const f32 view_btn_w = 32.0f * sc;
                const f32 sl_x = assets_x + assets_w - slider_w - 12.0f * sc;
                const f32 vb_x = sl_x - view_btn_w - 10.0f * sc;
                const f32 search_w = std::clamp(vb_x - ax - 14.0f * sc, 110.0f * sc, 256.0f * sc);
                const f32 search_x = vb_x - search_w - 8.0f * sc;

                // [Search assets...] real text input box
                if (search_x >= ax) {
                    if (uictx.text_input_box(9201u, search_x, at_y, search_w, at_h, cb_search_,
                                             "Search assets...", input, focused_text_id, true, nullptr, ui_time_sec_)) {
                        cb_grid_scroll_ = 0.0f;
                    }
                }

                // [Grid / List View] toggle
                {
                    const bool hov = !panel_input_blocked && (mx >= vb_x && mx <= vb_x + view_btn_w && my >= at_y && my <= at_y + at_h);
                    ui.rect_rounded(vb_x, at_y, view_btn_w, at_h, 7.0f * sc,
                                    cb_list_view_ ? col_selected : (hov ? col_card_hi : col_card),
                                    cb_list_view_ ? col_accent : col_border_hi, 1.0f * sc);
                    ui.icon(cb_list_view_ ? renderer::UiIcon::ListView : renderer::UiIcon::GridView,
                            vb_x + view_btn_w * 0.5f, at_y + at_h * 0.5f, 14.0f * sc, col_text);
                    if (hov) uictx.set_tooltip(cb_list_view_ ? "Switch to Thumbnail Grid View" : "Switch to Compact List View");
                    if (hov && lmb_press) cb_list_view_ = !cb_list_view_;
                }

                // Thumbnail Size Slider (exact nova-studio.html #34456b track + #2f7bff fill + #5b9bff knob!)
                {
                    const f32 sy_mid = at_y + at_h * 0.5f;
                    const bool hov = !panel_input_blocked && (mx >= sl_x - 4.0f * sc && mx <= sl_x + slider_w + 4.0f * sc && my >= at_y && my <= at_y + at_h);
                    if (hov && lmb_press) active_slider_id_ = 9210u;
                    if (!panel_input_blocked && active_slider_id_ == 9210u && lmb_down) {
                        const f32 t = std::clamp((mx - sl_x) / std::max(slider_w, 1.0f), 0.0f, 1.0f);
                        cb_thumb_size_ = 70.0f + t * 60.0f; // 70..130 px
                    }
                    const f32 frac = std::clamp((cb_thumb_size_ - 70.0f) / 60.0f, 0.0f, 1.0f);
                    ui.rect_rounded(sl_x, sy_mid - 2.0f * sc, slider_w, 4.0f * sc, 2.0f * sc, theme.well);
                    ui.rect_rounded(sl_x, sy_mid - 2.0f * sc, std::max(4.0f * sc, slider_w * frac), 4.0f * sc, 2.0f * sc, col_accent);
                    const f32 kx = sl_x + slider_w * frac;
                    ui.circle_filled(kx, sy_mid, 6.5f * sc, theme.accent_hover, 16);
                    ui.circle_filled(kx, sy_mid, 4.6f * sc, col_accent, 16);
                }

                // ---- UNREAL-STYLE SMART TYPE FILTER PILLS (All | 3D | Textures | Materials | Audio | Scenes | Scripts | Smart Actors | +Smart Actor | +Material)
                const f32 fp_y = at_y + at_h + 5.0f * sc;
                const f32 fp_h = 22.0f * sc;
                {
                    // Auto-seed starter Smart Actors so the Smart Actors count badge is populated right away.
                    ensure_starter_smart_actors_on_disk(world, false);

                    // Count each asset type once across current snapshot (O(N) tiny vector, zero allocations!)
                    std::array<u32, 10> type_cnt{};
                    if (snap) {
                        const std::string scope_prefix = (cb_current_folder_.empty() || cb_current_folder_ == "__prefabs__")
                            ? std::string{} : (cb_current_folder_ + "/");
                        for (const auto& e : snap->all_entries) {
                            if (e.type == nova::editor::AssetType::Folder) continue;
                            if (!scope_prefix.empty() && !e.rel_path.starts_with(scope_prefix)) continue;
                            const usize ti = static_cast<usize>(e.type);
                            if (ti < type_cnt.size()) ++type_cnt[ti];
                        }
                    }

                    const f32 mb_w = ui.measure_text("+ Material", 11.0f * sc) + 20.0f * sc;
                    const f32 mb_x = assets_x + assets_w - mb_w - 10.0f * sc;
                    const f32 sa_w = ui.measure_text("+ Smart Actor", 11.0f * sc) + 20.0f * sc;
                    const f32 sa_x = mb_x - sa_w - 6.0f * sc;

                    f32 fx = assets_x + 10.0f * sc;
                    const f32 max_fx = sa_x - 8.0f * sc;
                    auto draw_filter_pill = [&](std::string_view label, u32 bit, u32 cnt, const Vec4& acc) {
                        const bool is_all = (bit == 0u);
                        const bool active = is_all ? (cb_type_filter_mask_ == 0u) : ((cb_type_filter_mask_ & bit) != 0u);
                        const std::string txt = (!is_all && cnt > 0u)
                            ? std::format("{} {}", label, cnt)
                            : std::string(label);
                        const f32 fs = 11.0f * sc;
                        const f32 pw = ui.measure_text(txt, fs) + (is_all ? 16.0f : 22.0f) * sc;
                        if (fx + pw > max_fx) return;
                        const bool hov = !panel_input_blocked &&
                                         (mx >= fx && mx <= fx + pw && my >= fp_y && my <= fp_y + fp_h);
                        const Vec4 bg = active
                            ? Vec4{acc.x * 0.28f + 0.06f, acc.y * 0.28f + 0.08f, acc.z * 0.28f + 0.14f, 0.96f}
                            : (hov ? col_card_hi : col_card);
                        const Vec4 bd = active ? acc : (hov ? col_border_hi : col_border);
                        ui.rect_rounded(fx, fp_y, pw, fp_h, 11.0f * sc, bg, bd, 1.0f * sc);
                        f32 tx_pos = fx + 8.0f * sc;
                        if (!is_all) {
                            ui.circle_filled(fx + 9.0f * sc, fp_y + fp_h * 0.5f, 3.0f * sc, acc, 10);
                            tx_pos = fx + 16.0f * sc;
                        }
                        ui.text(tx_pos, uictx.text_y(fp_y, fp_h, fs), txt, fs, active ? col_text : col_muted);
                        if (hov && lmb_press) {
                            if (is_all) {
                                cb_type_filter_mask_ = 0u;
                            } else {
                                cb_type_filter_mask_ ^= bit;
                            }
                            if (cb_current_folder_ == "__prefabs__" && cb_type_filter_mask_ != 0u) {
                                cb_navigate_to("", false);
                            }
                            cb_grid_scroll_ = 0.0f;
                        }
                        fx += pw + 5.0f * sc;
                    };

                    using AT = nova::editor::AssetType;
                    draw_filter_pill("All",          0u,                                   0u,                              col_accent);
                    draw_filter_pill("3D",           1u << static_cast<u32>(AT::Model),    type_cnt[static_cast<usize>(AT::Model)],    Vec4{0.31f, 0.65f, 1.00f, 1.0f});
                    draw_filter_pill("Textures",     1u << static_cast<u32>(AT::Texture),  type_cnt[static_cast<usize>(AT::Texture)],  Vec4{0.20f, 0.83f, 0.60f, 1.0f});
                    draw_filter_pill("Materials",    1u << static_cast<u32>(AT::Material), type_cnt[static_cast<usize>(AT::Material)], Vec4{0.72f, 0.42f, 1.00f, 1.0f});
                    draw_filter_pill("Audio",        1u << static_cast<u32>(AT::Audio),    type_cnt[static_cast<usize>(AT::Audio)],    Vec4{0.96f, 0.65f, 0.16f, 1.0f});
                    draw_filter_pill("Scenes",       1u << static_cast<u32>(AT::Scene),    type_cnt[static_cast<usize>(AT::Scene)],    Vec4{0.22f, 0.75f, 0.97f, 1.0f});
                    draw_filter_pill("Scripts",      1u << static_cast<u32>(AT::Script),   type_cnt[static_cast<usize>(AT::Script)],   Vec4{0.95f, 0.45f, 0.72f, 1.0f});
                    draw_filter_pill("Smart Actors", 1u << static_cast<u32>(AT::Prefab),   type_cnt[static_cast<usize>(AT::Prefab)],   Vec4{0.18f, 0.94f, 0.72f, 1.0f});

                    // Right-aligned quick [+ Smart Actor] button -> creates a new .nova.prefab.json & opens Actor Studio!
                    const Vec4 smart_acc{0.18f, 0.94f, 0.72f, 1.0f};
                    const bool hov_sa = !panel_input_blocked &&
                                        (mx >= sa_x && mx <= sa_x + sa_w && my >= fp_y && my <= fp_y + fp_h);
                    ui.rect_rounded(sa_x, fp_y, sa_w, fp_h, 11.0f * sc,
                                    hov_sa ? Vec4{0.10f, 0.28f, 0.24f, 1.0f} : Vec4{0.08f, 0.19f, 0.17f, 0.95f},
                                    smart_acc, 1.0f * sc);
                    ui.text(sa_x + 10.0f * sc, uictx.text_y(fp_y, fp_h, 11.0f * sc), "+ Smart Actor", 11.0f * sc, col_text);
                    if (hov_sa) uictx.set_tooltip("Create a new Smart Actor (.nova.prefab.json) & open Actor Studio");
                    if (hov_sa && lmb_press && actor_asset_writes_allowed("creating a Smart Actor")) {
                        const std::string target_f = (cb_current_folder_.empty() || cb_current_folder_ == "__prefabs__")
                            ? std::string("Prefabs")
                            : cb_current_folder_;
                        const std::filesystem::path dir = asset_vfs_.root() / std::filesystem::path(target_f);
                        std::error_code ec;
                        std::filesystem::create_directories(dir, ec);
                        std::string stem = "New_Smart_Actor";
                        std::filesystem::path dst = dir / (stem + ".nova.prefab.json");
                        for (int n = 2; std::filesystem::exists(dst, ec) && n < 1000; ++n) {
                            stem = "New_Smart_Actor_" + std::to_string(n);
                            dst = dir / (stem + ".nova.prefab.json");
                        }
                        const std::string rel = target_f + "/" + stem + ".nova.prefab.json";
                        CraftEntity base{};
                        base.name = stem;
                        base.kind = EntityKind::Mesh;
                        assign_mesh_from_tag(base, "crate", world);
                        configure_smart_actor_preset(base, SmartActorRole::CustomPrefab, world);
                        base.has_collider = true;
                        base.smart->prefab_path = rel;
                        if (write_smart_actor_prefab_file(dst, {&base}, stem)) {
                            asset_vfs_.request_rescan();
                            cb_selected_rel_ = rel;
                            open_actor_studio_file(dst);
                            toast("Created Smart Actor -> " + rel);
                        } else {
                            toast("Failed to create Smart Actor: " + rel);
                        }
                    }

                    // Right-aligned quick [+ Material] button -> creates & opens Visual PBR Material Graph!
                    const bool hov_m = !panel_input_blocked &&
                                       (mx >= mb_x && mx <= mb_x + mb_w && my >= fp_y && my <= fp_y + fp_h);
                    const Vec4 mat_acc{0.72f, 0.42f, 1.00f, 1.0f};
                    ui.rect_rounded(mb_x, fp_y, mb_w, fp_h, 11.0f * sc,
                                    hov_m ? Vec4{0.22f, 0.14f, 0.36f, 1.0f} : Vec4{0.14f, 0.10f, 0.24f, 0.95f},
                                    mat_acc, 1.0f * sc);
                    ui.text(mb_x + 10.0f * sc, uictx.text_y(fp_y, fp_h, 11.0f * sc), "+ Material", 11.0f * sc, col_text);
                    if (hov_m) uictx.set_tooltip("Create .nova.mat.json & open Visual PBR Material Graph");
                    if (hov_m && lmb_press) {
                        const std::string target_f = (cb_current_folder_ == "__prefabs__") ? std::string("Materials") : cb_current_folder_;
                        const std::string rel = asset_vfs_.create_material_asset(target_f, "PBR_Material");
                        if (!rel.empty()) {
                            cb_selected_rel_ = rel;
                            open_material_graph_file(asset_vfs_.root() / std::filesystem::path(rel));
                        } else {
                            open_material_graph_for_selected();
                        }
                    }
                }

                // ---- VIRTUALIZED ASSET GRID / LIST AREA (.agrid)
                const f32 grid_x = assets_x + 8.0f * sc;
                const f32 grid_y = fp_y + fp_h + 5.0f * sc;
                const f32 grid_w = std::max(60.0f * sc, assets_w - 16.0f * sc);
                const f32 grid_h = std::max(24.0f * sc, (body_y + body_h - 6.0f * sc) - grid_y);
                const bool over_grid = !panel_input_blocked &&
                                       (mx >= grid_x && mx <= grid_x + grid_w && my >= grid_y && my <= grid_y + grid_h);
                if (over_grid && !rmb && std::abs(input.wheel_delta()) > 0.01f) {
                    cb_grid_scroll_ = std::max(0.0f, cb_grid_scroll_ - input.wheel_delta() * 44.0f * sc);
                }

                // Handle keyboard shortcuts when hovering Content Browser (F2 Rename, Delete, Alt+Left/Right)
                if (focused_text_id == 0 && !cb_selected_rel_.empty() && cb_current_folder_ != "__prefabs__") {
                    if (input.was_pressed(platform::Key::F2)) {
                        cb_renaming_rel_ = cb_selected_rel_;
                        cb_rename_buf_ = std::filesystem::path(cb_selected_rel_).filename().string();
                        focused_text_id = 9202u;
                    }
                    if (over_grid && input.was_pressed(platform::Key::Delete)) {
                        const std::string doomed = cb_selected_rel_;
                        if (asset_vfs_.delete_entry(doomed, true)) {
                            cb_selected_rel_.clear();
                            toast("Moved to Recycle Bin: " + doomed);
                        }
                    }
                }
                if (focused_text_id == 0 && (input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt))) {
                    if (input.was_pressed(platform::Key::Left))  cb_go_back();
                    if (input.was_pressed(platform::Key::Right)) cb_go_forward();
                }

                ui.push_clip(grid_x, grid_y, grid_w, grid_h);
                bool hit_any_asset_item = false;

                if (cb_current_folder_ == "__prefabs__") {
                    // Render Built-in PBR Prefabs as native Content Browser cards (100% draggable into 3D viewport!)
                    const f32 item_w = cb_thumb_size_ * sc;
                    const f32 item_h = (cb_thumb_size_ * 0.86f + 26.0f) * sc;
                    const f32 igap = 10.0f * sc;
                    const int cols = std::max(1, static_cast<int>((grid_w + igap) / (item_w + igap)));
                    const int total_rows = (static_cast<int>(prefabs_.size()) + cols - 1) / cols;
                    const f32 total_h = static_cast<f32>(total_rows) * (item_h + igap);
                    cb_grid_scroll_ = std::clamp(cb_grid_scroll_, 0.0f, std::max(0.0f, total_h - grid_h + 8.0f * sc));

                    for (usize pi = 0; pi < prefabs_.size(); ++pi) {
                        const auto& pf = prefabs_[pi];
                        if (!cb_search_.empty()) {
                            std::string lo = pf.label, q = cb_search_;
                            for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                            for (char& c : q)  c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                            if (lo.find(q) == std::string::npos) continue;
                        }
                        const int r = static_cast<int>(pi) / cols;
                        const int c = static_cast<int>(pi) % cols;
                        const f32 ix = grid_x + static_cast<f32>(c) * (item_w + igap);
                        const f32 iy = grid_y + static_cast<f32>(r) * (item_h + igap) - cb_grid_scroll_;
                        if (iy + item_h < grid_y || iy > grid_y + grid_h) continue;

                        const bool hov = over_grid && (mx >= ix && mx <= ix + item_w && my >= iy && my <= iy + item_h);
                        const bool dragging_this = (dragging_prefab_ == static_cast<int>(pi));
                        if (dragging_this) ui.rect_rounded(ix, iy, item_w, item_h, 8.0f * sc, col_selected, col_accent, 1.2f * sc);
                        else if (hov) ui.rect_rounded(ix, iy, item_w, item_h, 8.0f * sc, col_card_hi);

                        const f32 card_h = item_h - 24.0f * sc;
                        const f32 pad_c = 4.0f * sc;
                        ui.rect_rounded(ix + pad_c, iy + pad_c, item_w - pad_c * 2.0f, card_h - pad_c, 9.0f * sc, col_card);
                        if (pf.thumb.valid()) {
                            ui.textured_rect(ix + pad_c + 3.0f * sc, iy + pad_c + 3.0f * sc,
                                             item_w - pad_c * 2.0f - 6.0f * sc, card_h - pad_c - 6.0f * sc, pf.thumb);
                        } else {
                            ui.rect_rounded(ix + pad_c + 4.0f * sc, iy + pad_c + 4.0f * sc,
                                            item_w - pad_c * 2.0f - 8.0f * sc, card_h - pad_c - 8.0f * sc, 6.0f * sc, pf.fallback_tint);
                        }
                        const f32 lfs = 12.0f * sc;
                        const std::string lbl = renderer::ui_fit_label(ui, pf.label, lfs, item_w - 6.0f * sc);
                        const f32 tw = ui.measure_text(lbl, lfs);
                        ui.text(ix + (item_w - tw) * 0.5f, iy + card_h + 4.0f * sc, lbl, lfs, col_text);
                        if (hov && lmb_press) {
                            dragging_prefab_ = static_cast<int>(pi);
                            hit_any_asset_item = true;
                        }
                    }
                } else {
                    // Real VFS entries (smart Unreal-style recursive type filtering + instant text search!)
                    std::vector<const nova::editor::AssetEntry*> visible_entries;
                    if (!cb_search_.empty() || cb_type_filter_mask_ != 0u) {
                        const auto matches = !cb_search_.empty()
                            ? snap->search(cb_search_, cb_current_folder_, true)
                            : [&]() {
                                  std::vector<const nova::editor::AssetEntry*> all_f;
                                  const std::string scope_prefix = cb_current_folder_.empty()
                                      ? std::string{} : (cb_current_folder_ + "/");
                                  for (const auto& e : snap->all_entries) {
                                      if (e.type == nova::editor::AssetType::Folder) continue;
                                      if (!scope_prefix.empty() && !e.rel_path.starts_with(scope_prefix)) continue;
                                      all_f.push_back(&e);
                                  }
                                  return all_f;
                              }();
                        visible_entries.reserve(matches.size());
                        for (const auto* ep : matches) {
                            if (cb_type_filter_mask_ == 0u ||
                                ((cb_type_filter_mask_ & (1u << static_cast<u32>(ep->type))) != 0u)) {
                                visible_entries.push_back(ep);
                            }
                        }
                    } else {
                        const auto& folder_items = snap->entries_in(cb_current_folder_);
                        visible_entries.reserve(folder_items.size());
                        for (const auto& e : folder_items) visible_entries.push_back(&e);
                    }

                    // Auto-seed starter AAA Smart Actors into Assets/Prefabs/ on first open (non-destructive)
                    ensure_starter_smart_actors_on_disk(world, false);

                    auto open_asset_entry = [&](const nova::editor::AssetEntry& e) {
                        if (e.rel_path.ends_with(".nova.fx.json")) {
                            open_particle_fx_file(e.abs_path);
                            return;
                        }
                        if (e.rel_path.ends_with(".nova.cutscene.json")) {
                            open_cutscene_file(e.abs_path);
                            return;
                        }
                        if (e.rel_path.ends_with(".nova.loc.json")) {
                            open_localization_file(e.abs_path);
                            return;
                        }
                        if (e.type == nova::editor::AssetType::Folder) {
                            cb_navigate_to(e.rel_path, true);
                        } else if (e.type == nova::editor::AssetType::Prefab) {
                            // Double-Click opens unified NOVA Actor Studio! (Drag & Drop spawns in 3D scene!)
                            open_actor_studio_file(e.abs_path);
                        } else if (e.type == nova::editor::AssetType::Model) {
                            open_model_asset_studio(e, true);
                        } else if (e.type == nova::editor::AssetType::Material) {
                            open_material_graph_file(e.abs_path);
                        } else if (e.type == nova::editor::AssetType::Texture) {
                            if (renderer::is_hdri_extension(e.abs_path)) {
                                (void)load_hdri_file(e.abs_path, world, true);
                            } else {
                                (void)apply_texture_file_to_entity(e.abs_path, selected, world);
                            }
                        } else if (e.type == nova::editor::AssetType::Audio) {
                            audition_audio_file(e.abs_path);
                        } else if (e.type == nova::editor::AssetType::Scene) {
                            (void)load_scene_json(e.abs_path, world);
                        } else if (e.type == nova::editor::AssetType::Script) {
                            const std::string ext_s = e.abs_path.extension().string();
                            if (selected >= 0 && selected < static_cast<int>(entities.size()) && (ext_s == ".lua" || ext_s == ".LUA")) {
                                auto& sel_ent = entities[static_cast<usize>(selected)];
                                sel_ent.script_path = e.rel_path;
                                sel_ent.script_enabled = true;
                                sel_ent.script_run_in_editor = true;
                                script_engine_.remove_entity(ensure_entity_guid(sel_ent));
                                scene_dirty = true;
                                toast("Attached " + e.name + " -> " + sel_ent.name + " (Live Hot-Reload ON)");
                            } else {
                                open_external_file(e.abs_path);
                                toast("Opened script: " + e.name);
                            }
                        } else {
                            toast("Selected: " + e.name);
                        }
                    };

                    if (visible_entries.empty()) {
                        const std::string empty_msg = cb_search_.empty()
                            ? "Folder is empty — Drop files here or click Import / New Folder"
                            : ("No assets matching \"" + cb_search_ + "\"");
                        const f32 ew = ui.measure_text(empty_msg, 12.5f * sc);
                        ui.text(grid_x + std::max(12.0f * sc, (grid_w - ew) * 0.5f),
                                grid_y + grid_h * 0.42f, empty_msg, 12.5f * sc, col_muted);
                    } else if (cb_list_view_) {
                        // Compact Virtualized List View
                        const f32 rh = 26.0f * sc;
                        const f32 total_h = static_cast<f32>(visible_entries.size()) * rh;
                        cb_grid_scroll_ = std::clamp(cb_grid_scroll_, 0.0f, std::max(0.0f, total_h - grid_h + 6.0f * sc));
                        const usize first_i = static_cast<usize>(std::max(0.0f, std::floor(cb_grid_scroll_ / rh)));
                        const usize last_i  = std::min(visible_entries.size(), first_i + static_cast<usize>(std::ceil(grid_h / rh)) + 2u);

                        for (usize idx = first_i; idx < last_i; ++idx) {
                            const auto& e = *visible_entries[idx];
                            const f32 ry = grid_y + static_cast<f32>(idx) * rh - cb_grid_scroll_;
                            const bool is_sel = (cb_selected_rel_ == e.rel_path);
                            const bool hov = over_grid && (mx >= grid_x && mx <= grid_x + grid_w && my >= ry && my <= ry + rh);
                            if (is_sel) ui.rect_rounded(grid_x, ry, grid_w - 4.0f * sc, rh - 1.0f * sc, 6.0f * sc, col_selected, col_accent, 1.0f * sc);
                            else if (hov) ui.rect_rounded(grid_x, ry, grid_w - 4.0f * sc, rh - 1.0f * sc, 6.0f * sc, col_card_hi);

                            if (e.type == nova::editor::AssetType::Folder) {
                                ui.draw_folder(grid_x + 8.0f * sc, ry + (rh - 13.0f * sc) * 0.5f, 15.5f * sc, 13.0f * sc);
                            } else {
                                const renderer::UiIcon ic =
                                    e.type == nova::editor::AssetType::Prefab   ? renderer::UiIcon::Layers
                                  : e.type == nova::editor::AssetType::Model    ? renderer::UiIcon::Cube
                                  : e.type == nova::editor::AssetType::Audio    ? renderer::UiIcon::Audio
                                  : e.type == nova::editor::AssetType::Material ? renderer::UiIcon::Material
                                  : e.type == nova::editor::AssetType::Scene    ? renderer::UiIcon::Scene
                                  : e.type == nova::editor::AssetType::Script   ? renderer::UiIcon::Script
                                                                                : renderer::UiIcon::Document;
                                ui.icon(ic, grid_x + 16.0f * sc, ry + rh * 0.5f, 13.5f * sc,
                                        e.type == nova::editor::AssetType::Prefab ? Vec4{0.18f, 0.94f, 0.72f, 1.0f}
                                      : (e.type == nova::editor::AssetType::Model ? col_accent : col_muted));
                            }

                            if (cb_renaming_rel_ == e.rel_path) {
                                bool committed = false;
                                (void)uictx.text_input_box(9202u, grid_x + 30.0f * sc, ry + 2.0f * sc, 240.0f * sc, rh - 4.0f * sc,
                                                           cb_rename_buf_, "", input, focused_text_id, false, &committed, ui_time_sec_);
                                if (committed || focused_text_id != 9202u) {
                                    std::string nrel;
                                    if (!cb_rename_buf_.empty() && asset_vfs_.rename_entry(e.rel_path, cb_rename_buf_, &nrel)) {
                                        cb_selected_rel_ = nrel;
                                        toast("Renamed -> " + cb_rename_buf_);
                                    }
                                    cb_renaming_rel_.clear();
                                }
                            } else {
                                ui.text(grid_x + 32.0f * sc, uictx.text_y(ry, rh, 12.5f * sc),
                                        renderer::ui_fit_label(ui, e.name, 12.5f * sc, grid_w * 0.55f), 12.5f * sc, col_text);
                            }
                            const char* tlbl = nova::editor::asset_type_label(e.type);
                            ui.text(grid_x + grid_w - 150.0f * sc, uictx.text_y(ry, rh, 11.5f * sc), tlbl, 11.5f * sc, col_muted);
                            if (e.type != nova::editor::AssetType::Folder) {
                                const std::string sz_str = e.size_bytes >= (1024ull * 1024ull)
                                    ? std::format("{:.1f} MB", static_cast<f64>(e.size_bytes) / (1024.0 * 1024.0))
                                    : std::format("{} KB", std::max<u64>(1, (e.size_bytes + 512) / 1024));
                                const f32 sw_t = ui.measure_text(sz_str, 11.0f * sc);
                                ui.text(grid_x + grid_w - sw_t - 10.0f * sc, uictx.text_y(ry, rh, 11.0f * sc), sz_str, 11.0f * sc, col_muted);
                            }

                            if (hov) {
                                hit_any_asset_item = true;
                                if (lmb_press) {
                                    cb_selected_rel_ = e.rel_path;
                                    cb_drag_.kind = (e.type == nova::editor::AssetType::Folder)
                                        ? renderer::UiDragKind::AssetFolder : renderer::UiDragKind::AssetFile;
                                    cb_drag_.label = e.rel_path;
                                    cb_drag_.path = e.abs_path;
                                    cb_drag_.guid = e.guid;
                                    cb_drag_start_ = {mx, my};
                                    cb_drag_started_ = false;
                                    // Dynamic Live Asset Studio Sync: clicking another 3D Model or Material updates the open studio seamlessly!
                                    if (win_mat_graph_.open) {
                                        if (e.type == nova::editor::AssetType::Model) {
                                            open_model_asset_studio(e, false);
                                        } else if (e.type == nova::editor::AssetType::Material) {
                                            open_material_graph_file(e.abs_path);
                                        }
                                    }
                                }
                                if (input.was_double_clicked(platform::MouseButton::Left)) {
                                    cb_drag_.clear();
                                    open_asset_entry(e);
                                }
                                if (input.was_pressed(platform::MouseButton::Right)) {
                                    cb_selected_rel_ = e.rel_path;
                                    cb_ctx_target_rel_ = e.rel_path;
                                    cb_ctx_menu_pos_ = {mx, my};
                                    cb_ctx_menu_open_ = true;
                                }
                            }
                        }
                    } else {
                        // Exact nova-studio.html Virtualized Thumbnail Grid View!
                        const f32 item_w = cb_thumb_size_ * sc;
                        const f32 card_h = (cb_thumb_size_ * 0.84f) * sc;
                        const f32 item_h = card_h + 26.0f * sc;
                        const f32 igap = 12.0f * sc;
                        const int cols = std::max(1, static_cast<int>((grid_w + igap) / (item_w + igap)));
                        const int total_rows = (static_cast<int>(visible_entries.size()) + cols - 1) / cols;
                        const f32 row_stride = item_h + igap;
                        const f32 total_h = static_cast<f32>(total_rows) * row_stride;
                        cb_grid_scroll_ = std::clamp(cb_grid_scroll_, 0.0f, std::max(0.0f, total_h - grid_h + 8.0f * sc));

                        const int first_row = std::max(0, static_cast<int>(std::floor(cb_grid_scroll_ / row_stride)));
                        const int last_row  = std::min(total_rows, first_row + static_cast<int>(std::ceil(grid_h / row_stride)) + 2);
                        const usize first_i = static_cast<usize>(first_row * cols);
                        const usize last_i  = std::min(visible_entries.size(), static_cast<usize>(last_row * cols));

                        for (usize idx = first_i; idx < last_i; ++idx) {
                            const auto& e = *visible_entries[idx];
                            const int r = static_cast<int>(idx) / cols;
                            const int c = static_cast<int>(idx) % cols;
                            const f32 ix = grid_x + static_cast<f32>(c) * (item_w + igap);
                            const f32 iy = grid_y + static_cast<f32>(r) * row_stride - cb_grid_scroll_;

                            const bool is_sel = (cb_selected_rel_ == e.rel_path);
                            const bool hov = over_grid && (mx >= ix && mx <= ix + item_w && my >= iy && my <= iy + item_h);
                            const bool drop_folder = hov && e.type == nova::editor::AssetType::Folder &&
                                                     cb_drag_.active() && cb_drag_started_ && cb_drag_.label != e.rel_path;

                            if (drop_folder) {
                                ui.rect_rounded(ix, iy, item_w, item_h, 8.0f * sc, renderer::ui_tint(col_selected, col_accent, 0.35f), col_accent, 1.4f * sc);
                            } else if (is_sel) {
                                ui.rect_rounded(ix, iy, item_w, item_h, 8.0f * sc, col_selected, col_accent, 1.0f * sc);
                            } else if (hov) {
                                ui.rect_rounded(ix, iy, item_w, item_h, 8.0f * sc, col_card_hi);
                            }

                            if (e.type == nova::editor::AssetType::Folder) {
                                // Big layered gold folder matching nova-studio.html (.item .big .folder)
                                const f32 fw = item_w * 0.68f;
                                const f32 fh = card_h * 0.64f;
                                ui.draw_folder(ix + (item_w - fw) * 0.5f, iy + (card_h - fh) * 0.5f + 4.0f * sc, fw, fh);
                                if (e.child_count > 0) {
                                    const std::string bc = std::to_string(e.child_count);
                                    const f32 bw = ui.measure_text(bc, 10.0f * sc) + 8.0f * sc;
                                    ui.rect_rounded(ix + item_w - bw - 6.0f * sc, iy + 6.0f * sc, bw, 15.0f * sc, 7.5f * sc,
                                                    renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.88f), col_border_hi, 1.0f * sc);
                                    ui.text(ix + item_w - bw - 2.0f * sc, iy + 7.5f * sc, bc, 10.0f * sc, col_muted);
                                }
                            } else {
                                // Asset preview card.
                                const f32 pad_c = 4.0f * sc;
                                const f32 cx0 = ix + pad_c, cy0 = iy + pad_c;
                                const f32 cw = item_w - pad_c * 2.0f, ch = card_h - pad_c;
                                ui.rect_rounded(cx0, cy0, cw, ch, 9.0f * sc, renderer::kNovaStudioTheme.card,
                                                is_sel ? col_accent : col_border, 1.0f * sc);

                                if (e.type == nova::editor::AssetType::Texture) {
                                    const rhi::TextureHandle th = thumb_cache_.get_or_request(e.abs_path, e.mtime_sec);
                                    if (th.valid()) {
                                        ui.textured_rect(cx0 + 3.0f * sc, cy0 + 3.0f * sc, cw - 6.0f * sc, ch - 6.0f * sc, th);
                                    } else {
                                        ui.icon(renderer::UiIcon::Document, cx0 + cw * 0.5f, cy0 + ch * 0.5f, 22.0f * sc, col_muted);
                                    }
                                } else if (e.type == nova::editor::AssetType::Model) {
                                    const rhi::TextureHandle th = thumb_cache_.get_or_request(e.abs_path, e.mtime_sec);
                                    if (th.valid()) {
                                        ui.textured_rect(cx0 + 3.0f * sc, cy0 + 3.0f * sc, cw - 6.0f * sc, ch - 6.0f * sc, th);
                                    } else {
                                        ui.icon(renderer::UiIcon::Cube, cx0 + cw * 0.5f, cy0 + ch * 0.48f, std::min(cw, ch) * 0.44f,
                                                Vec4{0.32f, 0.78f, 1.0f, 1.0f});
                                    }
                                    // Extension / .vgeo status pill
                                    const char* badge = e.has_vgeo_cache ? "VGEO" : "GLB";
                                    const Vec4 bcol = e.has_vgeo_cache ? col_green : col_accent;
                                    ui.rect_rounded(cx0 + 5.0f * sc, cy0 + ch - 17.0f * sc, 34.0f * sc, 13.0f * sc, 4.0f * sc,
                                                    renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.84f), bcol, 0.8f * sc);
                                    ui.text(cx0 + 9.0f * sc, cy0 + ch - 15.5f * sc, badge, 9.5f * sc, bcol);
                                } else if (e.type == nova::editor::AssetType::Material) {
                                    const rhi::TextureHandle th = thumb_cache_.get_or_request(e.abs_path, e.mtime_sec);
                                    if (th.valid()) {
                                        ui.textured_rect(cx0 + 3.0f * sc, cy0 + 3.0f * sc, cw - 6.0f * sc, ch - 6.0f * sc, th);
                                    } else {
                                        const f32 sr = std::min(cw, ch) * 0.30f;
                                        ui.circle_filled(cx0 + cw * 0.5f, cy0 + ch * 0.5f, sr, Vec4{0.34f, 0.42f, 0.56f, 1.0f}, 24);
                                        ui.circle_filled(cx0 + cw * 0.5f - sr * 0.28f, cy0 + ch * 0.5f - sr * 0.28f, sr * 0.34f, Vec4{0.86f, 0.90f, 0.98f, 0.75f}, 16);
                                    }
                                    const Vec4 mcol{0.76f, 0.48f, 1.0f, 1.0f};
                                    ui.rect_rounded(cx0 + 5.0f * sc, cy0 + ch - 17.0f * sc, 30.0f * sc, 13.0f * sc, 4.0f * sc,
                                                    renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.84f), mcol, 0.8f * sc);
                                    ui.text(cx0 + 9.0f * sc, cy0 + ch - 15.5f * sc, "MAT", 9.5f * sc, mcol);
                                } else if (e.type == nova::editor::AssetType::Audio) {
                                    ui.icon(renderer::UiIcon::Audio, cx0 + cw * 0.5f, cy0 + ch * 0.48f, std::min(cw, ch) * 0.42f,
                                            Vec4{0.23f, 0.88f, 0.55f, 1.0f});
                                    ui.text(cx0 + 6.0f * sc, cy0 + ch - 15.0f * sc, e.ext_lower == ".ogg" ? "OGG" : "WAV", 9.5f * sc, renderer::kNovaStudioTheme.positive_text);
                                } else if (e.type == nova::editor::AssetType::Prefab) {
                                    const Vec4 pcol{0.18f, 0.94f, 0.72f, 1.0f};
                                    ui.circle_filled(cx0 + cw * 0.5f, cy0 + ch * 0.44f, std::min(cw, ch) * 0.30f,
                                                     Vec4{0.08f, 0.28f, 0.24f, 0.65f}, 24);
                                    ui.icon(renderer::UiIcon::Layers, cx0 + cw * 0.5f, cy0 + ch * 0.44f, std::min(cw, ch) * 0.38f, pcol);
                                    ui.rect_rounded(cx0 + 5.0f * sc, cy0 + ch - 17.0f * sc, 42.0f * sc, 13.0f * sc, 4.0f * sc,
                                                    renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.88f), pcol, 0.9f * sc);
                                    ui.text(cx0 + 8.5f * sc, cy0 + ch - 15.5f * sc, "ACTOR", 9.2f * sc, pcol);
                                } else if (e.type == nova::editor::AssetType::Scene) {
                                    ui.icon(renderer::UiIcon::Scene, cx0 + cw * 0.5f, cy0 + ch * 0.48f, std::min(cw, ch) * 0.42f, col_amber);
                                    ui.text(cx0 + 6.0f * sc, cy0 + ch - 15.0f * sc, "SCENE", 9.5f * sc, col_amber);
                                } else {
                                    ui.icon(renderer::UiIcon::Script, cx0 + cw * 0.5f, cy0 + ch * 0.5f, std::min(cw, ch) * 0.38f, col_muted);
                                }
                            }

                            // Filename label or Inline Rename Input (F2)
                            if (cb_renaming_rel_ == e.rel_path) {
                                bool committed = false;
                                (void)uictx.text_input_box(9202u, ix + 2.0f * sc, iy + card_h + 2.0f * sc, item_w - 4.0f * sc, 22.0f * sc,
                                                           cb_rename_buf_, "", input, focused_text_id, false, &committed, ui_time_sec_);
                                if (committed || focused_text_id != 9202u) {
                                    std::string nrel;
                                    if (!cb_rename_buf_.empty() && asset_vfs_.rename_entry(e.rel_path, cb_rename_buf_, &nrel)) {
                                        cb_selected_rel_ = nrel;
                                        toast("Renamed -> " + cb_rename_buf_);
                                    }
                                    cb_renaming_rel_.clear();
                                }
                            } else {
                                const f32 lfs = 12.0f * sc;
                                const std::string lbl = renderer::ui_fit_label(ui, e.name, lfs, item_w - 6.0f * sc);
                                const f32 tw = ui.measure_text(lbl, lfs);
                                ui.text(ix + (item_w - tw) * 0.5f, iy + card_h + 5.0f * sc, lbl, lfs,
                                        is_sel ? col_text : col_muted);
                            }

                            if (hov) {
                                hit_any_asset_item = true;
                                uictx.set_tooltip(e.rel_path.empty() ? e.name : ("Assets/" + e.rel_path));
                                if (lmb_press) {
                                    cb_selected_rel_ = e.rel_path;
                                    cb_drag_.kind = (e.type == nova::editor::AssetType::Folder)
                                        ? renderer::UiDragKind::AssetFolder : renderer::UiDragKind::AssetFile;
                                    cb_drag_.label = e.rel_path;
                                    cb_drag_.path = e.abs_path;
                                    cb_drag_.guid = e.guid;
                                    cb_drag_start_ = {mx, my};
                                    cb_drag_started_ = false;
                                    // Dynamic Live Asset Studio Sync: clicking another 3D Model or Material updates the open studio seamlessly!
                                    if (win_mat_graph_.open) {
                                        if (e.type == nova::editor::AssetType::Model) {
                                            open_model_asset_studio(e, false);
                                        } else if (e.type == nova::editor::AssetType::Material) {
                                            open_material_graph_file(e.abs_path);
                                        }
                                    }
                                }
                                if (input.was_double_clicked(platform::MouseButton::Left)) {
                                    cb_drag_.clear();
                                    open_asset_entry(e);
                                }
                                if (input.was_pressed(platform::MouseButton::Right)) {
                                    cb_selected_rel_ = e.rel_path;
                                    cb_ctx_target_rel_ = e.rel_path;
                                    cb_ctx_menu_pos_ = {mx, my};
                                    cb_ctx_menu_open_ = true;
                                }
                                if (drop_folder && lmb_rel) {
                                    if (asset_vfs_.move_entry(cb_drag_.label, e.rel_path)) {
                                        toast("Moved -> " + e.name);
                                    }
                                    cb_drag_.clear();
                                    cb_drag_started_ = false;
                                }
                            }
                        }
                    }
                }
                ui.pop_clip();

                // Right-click on empty Content Browser area opens folder context menu!
                if (over_grid && !hit_any_asset_item && input.was_pressed(platform::MouseButton::Right) && cb_current_folder_ != "__prefabs__") {
                    cb_ctx_target_rel_.clear();
                    cb_ctx_menu_pos_ = {mx, my};
                    cb_ctx_menu_open_ = true;
                }
            }
        }

        // ---- Resolve active Content Browser Drag & Drop (threshold 6px so normal clicks stay crisp!)
        if (cb_drag_.active()) {
            if (lmb_down) {
                if (!cb_drag_started_ && std::hypot(mx - cb_drag_start_.x, my - cb_drag_start_.y) > 6.0f * sc) {
                    cb_drag_started_ = true;
                }
            } else if (lmb_rel) {
                if (cb_drag_started_ && cb_drag_.kind == renderer::UiDragKind::AssetFile && !over_content_browser_ &&
                    mx >= main_viewport_rect.x && mx <= main_viewport_rect.x + main_viewport_rect.z &&
                    my >= main_viewport_rect.y && my <= main_viewport_rect.y + main_viewport_rect.w) {
                    const auto at = nova::editor::classify_asset_path(cb_drag_.path, false);
                    if (at == nova::editor::AssetType::Prefab) {
                        const Vec3 drop_pos = raycast_ground(mx, my);
                        (void)spawn_smart_actor_from_file(cb_drag_.path, drop_pos, smart_drag_yaw_deg_, world);
                        smart_drag_yaw_deg_ = 0.0f;
                    } else if (at == nova::editor::AssetType::Model) {
                        const Vec3 drop_pos = raycast_ground(mx, my);
                        enqueue_async_import(cb_drag_.path, drop_pos);
                        toast("Dropping 3D model: " + cb_drag_.path.filename().string());
                    } else if (at == nova::editor::AssetType::Texture) {
                        // Pick hovered entity under drop cursor if possible, else apply to selected!
                        int hit_ent = selected;
                        Vec3 ro, rd;
                        screen_ray(mx, my, ro, rd);
                        f32 best_t = 1e9f;
                        for (usize ei = 0; ei < entities.size(); ++ei) {
                            const auto& ent = entities[ei];
                            if (!ent.visible || ent.locked) continue;
                            const Vec3 oc = ro - ent.world_center();
                            const f32 rad = std::max(0.35f, ent.bounding_radius());
                            const f32 b = math::dot(oc, rd);
                            const f32 c = math::dot(oc, oc) - rad * rad;
                            const f32 disc = b * b - c;
                            if (disc >= 0.0f) {
                                const f32 t = -b - std::sqrt(disc);
                                if (t > 0.05f && t < best_t) {
                                    best_t = t;
                                    hit_ent = static_cast<int>(ei);
                                }
                            }
                        }
                        if (renderer::is_hdri_extension(cb_drag_.path)) {
                            (void)load_hdri_file(cb_drag_.path, world, true);
                        } else {
                            if (hit_ent >= 0) selected = hit_ent;
                            (void)apply_texture_file_to_entity(cb_drag_.path, hit_ent, world);
                        }
                    } else if (at == nova::editor::AssetType::Material) {
                        int hit_ent = selected;
                        Vec3 ro, rd;
                        screen_ray(mx, my, ro, rd);
                        f32 best_t = 1e9f;
                        for (usize ei = 0; ei < entities.size(); ++ei) {
                            const auto& ent = entities[ei];
                            if (!ent.visible || ent.locked) continue;
                            const Vec3 oc = ro - ent.world_center();
                            const f32 rad = std::max(0.35f, ent.bounding_radius());
                            const f32 b = math::dot(oc, rd);
                            const f32 c = math::dot(oc, oc) - rad * rad;
                            const f32 disc = b * b - c;
                            if (disc >= 0.0f) {
                                const f32 t = -b - std::sqrt(disc);
                                if (t > 0.05f && t < best_t) {
                                    best_t = t;
                                    hit_ent = static_cast<int>(ei);
                                }
                            }
                        }
                        if (hit_ent >= 0) selected = hit_ent;
                        (void)apply_material_asset_to_entity(cb_drag_.path, hit_ent, world);
                    } else if (at == nova::editor::AssetType::Audio) {
                        audition_audio_file(cb_drag_.path);
                    } else if (at == nova::editor::AssetType::Scene) {
                        (void)load_scene_json(cb_drag_.path, world);
                    } else if (at == nova::editor::AssetType::Script) {
                        int hit_ent = selected;
                        Vec3 ro, rd;
                        screen_ray(mx, my, ro, rd);
                        f32 best_t = 1e9f;
                        for (usize ei = 0; ei < entities.size(); ++ei) {
                            const auto& ent = entities[ei];
                            if (!ent.visible || ent.locked) continue;
                            const Vec3 oc = ro - ent.world_center();
                            const f32 rad = std::max(0.35f, ent.bounding_radius());
                            const f32 b = math::dot(oc, rd);
                            const f32 c = math::dot(oc, oc) - rad * rad;
                            const f32 disc = b * b - c;
                            if (disc >= 0.0f) {
                                const f32 t = -b - std::sqrt(disc);
                                if (t > 0.05f && t < best_t) {
                                    best_t = t;
                                    hit_ent = static_cast<int>(ei);
                                }
                            }
                        }
                        if (hit_ent >= 0 && hit_ent < static_cast<int>(entities.size())) {
                            selected = hit_ent;
                            auto& target = entities[static_cast<usize>(hit_ent)];
                            target.script_path = cb_drag_.label;
                            target.script_enabled = true;
                            target.script_run_in_editor = true;
                            script_engine_.remove_entity(ensure_entity_guid(target));
                            scene_dirty = true;
                            toast("Attached Lua script -> " + target.name);
                        }
                    }
                }
                cb_drag_.clear();
                cb_drag_started_ = false;
            }
        }
