public:
    [[nodiscard]] bool has_large_floating_window_open() const noexcept {
        return (win_rig_studio_.open && !win_rig_studio_.minimized) ||
               (win_mat_graph_.open && !win_mat_graph_.minimized) ||
               (win_pawn_studio_.open && !win_pawn_studio_.minimized) ||
               (win_actor_studio_.open && !win_actor_studio_.minimized) ||
               (win_level_wiring_.open && !win_level_wiring_.minimized) ||
               (win_hdri_studio_.open && !win_hdri_studio_.minimized) ||
               (win_fracture_studio_.open && !win_fracture_studio_.minimized) ||
               (win_grid_box_studio_.open && !win_grid_box_studio_.minimized);
    }

    // NOVA Hyper-Fluid: true when the 3D viewport is 100% covered (Project Hub or full non-split docked Studio tab).
    [[nodiscard]] bool is_viewport_occluded() const noexcept {
        if (project_hub) return true;
        if (editor_mode && !viewport_maximized && !dock_split_mode_ && active_dock_tab_ >= 0) {
            if (const auto* w = floating_window_by_id(active_dock_tab_); w && w->open && w->docked) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] gameplay::PawnSystem& pawn_system() noexcept { return pawn_sys_; }
    [[nodiscard]] const gameplay::PawnSystem& pawn_system() const noexcept { return pawn_sys_; }
    [[nodiscard]] bool has_pawn_character_gpu() const noexcept { return !pawn_gpu_meshes_.empty(); }
    [[nodiscard]] gameplay::AnimSlot pawn_preview_slot() const noexcept {
        return (pawn_ui_.preview_slot >= 0 && pawn_ui_.preview_slot < static_cast<int>(gameplay::kAnimSlotCount))
                   ? static_cast<gameplay::AnimSlot>(pawn_ui_.preview_slot)
                   : gameplay::AnimSlot::Count;
    }

private:
    ProjectAction pending_project_action_ = ProjectAction::None;
    std::filesystem::path pending_project_path_;
    std::string project_startup_scene_ = "Scenes/Main.nscene";
    // .nscene editable meshes waiting to be applied while the scene graph loads (by entity name, in save order)
    struct PendingPolyMesh {
        renderer::PolyMesh mesh;
        std::vector<Vec4> slot_colors;
    };
    std::map<std::string, std::vector<PendingPolyMesh>> pending_pmesh_;   // files without PMGD: matched by name
    std::unordered_map<u64, PendingPolyMesh> pending_pmesh_guid_;         // PMGD present: matched by entity GUID
    std::unordered_map<u64, guerrilla::scnio::RecordReader> pending_entx_; // ENTX records by entity GUID
    std::vector<u8> entx_blob_;   // backing bytes of pending_entx_
    std::vector<u8> setx_blob_;
    std::unordered_set<usize> claimed_load_; // entities already matched during this scene load
    f32 autosave_timer_ = 0.0f;
    int autosave_slot_ = 0;
    bool show_exit_dialog_ = false;
    bool show_file_menu_ = false;
    f32 file_menu_x_ = 0.0f;
    std::vector<std::filesystem::path> recent_projects_;
    bool loading_scene_ = false;
    bool conversion_pending_save_ = false;
    std::unordered_map<std::string, std::filesystem::path> project_asset_cache_;

    [[nodiscard]] std::filesystem::path recent_projects_file() const {
#ifdef _WIN32
        const char* base = std::getenv("APPDATA");
        if (base && *base) return std::filesystem::path(base) / "NOVA PRISM" / "recent-projects.txt";
#endif
        const char* home = std::getenv("HOME");
        if (home && *home) return std::filesystem::path(home) / ".config" / "nova-prism" / "recent-projects.txt";
        return {};
    }

    [[nodiscard]] std::pair<std::filesystem::path, std::filesystem::path>
    normalize_new_project_location(const std::filesystem::path& selected_path) const {
        constexpr std::string_view suffix = ".nova-project.json";
        std::string base = selected_path.filename().string();
        if (base.size() >= suffix.size() &&
            base.compare(base.size() - suffix.size(), suffix.size(), suffix) == 0) {
            base.resize(base.size() - suffix.size());
        } else {
            base = selected_path.stem().string();
        }
        if (base.empty()) base = "NOVA Project";
        const auto parent = selected_path.parent_path().empty() ? std::filesystem::current_path() : selected_path.parent_path();
        const auto root = parent / base;
        return {root, root / (base + std::string(suffix))};
    }

    [[nodiscard]] bool project_folder_is_empty_or_missing(const std::filesystem::path& root) const {
        std::error_code ec;
        if (!std::filesystem::exists(root, ec)) return !ec;
        if (ec || !std::filesystem::is_directory(root, ec) || ec) return false;
        return std::filesystem::directory_iterator(root, ec) == std::filesystem::directory_iterator{} && !ec;
    }

    static std::string canonical_project_key(const std::filesystem::path& p) {
        std::error_code ec;
        auto norm = std::filesystem::weakly_canonical(p, ec);
        std::string s = (ec ? p.lexically_normal() : norm).generic_string();
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    void load_recent_projects() {
        recent_projects_.clear();
        const auto path = recent_projects_file();
        if (path.empty()) return;
        std::ifstream f(path, std::ios::binary);
        std::string line;
        std::vector<std::string> seen;
        while (std::getline(f, line) && recent_projects_.size() < 8) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
            if (line.empty()) continue;
            std::error_code ec;
            const std::filesystem::path manifest = std::filesystem::path(line).lexically_normal();
            if (!std::filesystem::exists(manifest, ec)) continue;
            const std::string key = canonical_project_key(manifest);
            if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
            seen.push_back(key);
            recent_projects_.push_back(manifest);
        }
    }

    void remember_project(const std::filesystem::path& manifest) {
        if (manifest.empty()) return;
        std::error_code ec;
        const auto normalized = std::filesystem::absolute(manifest, ec).lexically_normal();
        const auto value = ec ? manifest : normalized;
        const std::string vkey = canonical_project_key(value);
        std::erase_if(recent_projects_, [&](const std::filesystem::path& p) {
            return canonical_project_key(p) == vkey;
        });
        recent_projects_.insert(recent_projects_.begin(), value);
        if (recent_projects_.size() > 8) recent_projects_.resize(8);
        const auto path = recent_projects_file();
        if (path.empty()) return;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return;
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (const auto& recent : recent_projects_) f << recent.string() << '\n';
    }

    void remove_recent_project(const std::filesystem::path& manifest) {
        std::erase(recent_projects_, manifest);
        std::error_code ec;
        const auto path = recent_projects_file();
        if (path.empty()) return;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return;
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) return;
        for (const auto& recent : recent_projects_) f << recent.string() << '\n';
    }

    int hub_right_tab_ = 0; // 0 = Recent Projects, 1 = Templates & Demos
    std::string hub_search_{};
    f32 hub_left_scroll_ = 0.0f;
    f32 hub_right_scroll_ = 0.0f;

    WindowAction draw_exit_confirmation(renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                        f32 width, f32 height, f32 sc, f32 mx, f32 my, bool lmb_press) {
        const renderer::UiTheme& th = renderer::kNovaStudioTheme;
        const Vec4 text = th.text;
        const Vec4 muted = th.muted_text;
        const Vec4 border = th.border_strong;
        ui.rect(0.0f, 0.0f, width, height, th.scrim);
        const f32 pw = std::min(500.0f * sc, width - 32.0f * sc);
        const f32 ph = 218.0f * sc;
        const f32 px = (width - pw) * 0.5f;
        const f32 py = (height - ph) * 0.5f;
        ui.rect_shadow(px, py + 10.0f * sc, pw, ph, th.radius_lg * sc, 40.0f * sc, renderer::ui_alpha(th.shadow, 0.65f));
        ui.rect_rounded(px, py, pw, ph, th.radius_lg * sc, th.card, border, 1.0f * sc);
        ui.rect_rounded(px + 24.0f * sc, py + 26.0f * sc, 3.0f * sc, 16.0f * sc, 1.5f * sc, th.warning);
        ui.text(px + 34.0f * sc, py + 24.0f * sc, "Unsaved changes", 18.0f * sc, text);
        ui.text(px + 24.0f * sc, py + 57.0f * sc, "Save changes before leaving this scene?", 14.0f * sc, muted);
        const f32 gap = 8.0f * sc;
        const f32 bh = 38.0f * sc;
        const f32 bw = (pw - 48.0f * sc - gap * 2.0f) / 3.0f;
        const f32 by = py + ph - bh - 20.0f * sc;
        const f32 bx = px + 24.0f * sc;
        // kind: 0 = secondary, 1 = destructive (outlined red), 2 = primary (solid)
        auto button = [&](f32 x, std::string_view label, int kind) {
            const bool hover = mx >= x && mx <= x + bw && my >= by && my <= by + bh;
            const f32 rad = th.radius_md * sc;
            Vec4 bg = hover ? th.card_hover : th.panel_header;
            Vec4 bd = hover ? th.border_strong : th.border;
            Vec4 ink = text;
            if (kind == 1) {
                bg = hover ? renderer::ui_tint(th.card, th.danger, 0.22f) : th.card;
                bd = renderer::ui_alpha(th.danger, hover ? 0.90f : 0.55f);
                ink = th.text;
            } else if (kind == 2) {
                ui.rect_shadow(x, by + 1.5f * sc, bw, bh, rad, 7.0f * sc, renderer::ui_alpha(th.shadow, 0.45f));
                bg = hover ? renderer::ui_shade(th.accent, -0.10f) : th.accent;
                bd = Vec4{0, 0, 0, 0};
                ink = th.on_accent;
            }
            ui.rect_rounded(x, by, bw, bh, rad, bg, bd, 1.0f * sc);
            const f32 fsz = 13.0f * sc;
            const f32 tw = ui.measure_text(label, fsz);
            ui.text(x + (bw - tw) * 0.5f, by + (bh - fsz) * 0.5f - 1.0f * sc, label, fsz, ink);
            return hover && lmb_press;
        };
        if (button(bx, "Cancel", 0))
            return resolve_exit_dialog(false, false, world);
        if (button(bx + bw + gap, "Don't Save", 1))
            return resolve_exit_dialog(false, true, world);
        if (button(bx + (bw + gap) * 2.0f, "Save", 2))
            return resolve_exit_dialog(true, false, world);
        return WindowAction::None;
    }

    WindowAction draw_project_hub(renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                  const platform::Input& input,
                                  f32 width, f32 height, f32 sc, f32 mx, f32 my, bool lmb_press,
                                  bool is_maximized) {
        pointer_over_ui_ = true;
        const renderer::UiTheme& th = renderer::kNovaStudioTheme;
        const Vec4 text = th.text;
        const Vec4 muted = th.muted_text;
        const Vec4 border = th.border;
        const Vec4 accent = th.accent;
        const bool modal_open = show_exit_dialog_;
        const bool click_ok = lmb_press && !modal_open;
        auto hit = [&](f32 x, f32 y, f32 w, f32 h) -> bool {
            return !modal_open && mx >= x && mx <= x + w && my >= y && my <= y + h;
        };

        renderer::UiCtx hub_uictx{ui, sc, width, height, mx, my,
                                  !modal_open && input.is_down(platform::MouseButton::Left),
                                  click_ok, input.wheel_delta(), modal_open, active_slider_id_};
        hub_uictx.lmb_release = !modal_open && input.was_released(platform::MouseButton::Left);

        // ---- Background & Draggable Top Chrome Bar with Native Window Controls (_, [], X) ----
        const f32 top_h = 58.0f * sc;
        ui.rect(0.0f, 0.0f, width, height, th.chrome);
        ui.rect(0.0f, 0.0f, width, top_h, th.panel);
        ui.rect(0.0f, top_h - 1.0f * sc, width, 1.0f * sc, border);
        ui.draw_nova_logo(18.0f * sc, (top_h - 30.0f * sc) * 0.5f, 30.0f * sc);
        const f32 brand_x = 56.0f * sc;
        const f32 brand_fs = 18.0f * sc;
        ui.text(brand_x, (top_h - brand_fs) * 0.5f, "NOVA Studio 1.0", brand_fs, text);
        const f32 sep_x = brand_x + ui.measure_text("NOVA Studio 1.0", brand_fs) + 14.0f * sc;
        ui.rect(sep_x, top_h * 0.5f - 9.0f * sc, 1.5f * sc, 18.0f * sc, border);
        ui.text(sep_x + 14.0f * sc, (top_h - 12.5f * sc) * 0.5f, "PROJECT HUB", 12.5f * sc, muted);

        WindowAction result = WindowAction::None;

        // Top-right native-style window control buttons (Minimize / Maximize / Close)
        const f32 wbtn_w = 40.0f * sc;
        const f32 wbtn_h = top_h - 1.0f * sc;
        const f32 wclose_x = width - wbtn_w;
        const f32 wmax_x = wclose_x - wbtn_w;
        const f32 wmin_x = wmax_x - wbtn_w;
        f32 drag_right = wmin_x - 8.0f * sc;

        {
            const bool h_min = hit(wmin_x, 0.0f, wbtn_w, wbtn_h);
            const bool h_max = hit(wmax_x, 0.0f, wbtn_w, wbtn_h);
            const bool h_cls = hit(wclose_x, 0.0f, wbtn_w, wbtn_h);
            if (h_min) ui.rect(wmin_x, 0.0f, wbtn_w, wbtn_h, th.card_hover);
            if (h_max) ui.rect(wmax_x, 0.0f, wbtn_w, wbtn_h, th.card_hover);
            if (h_cls) ui.rect(wclose_x, 0.0f, wbtn_w, wbtn_h, renderer::ui_alpha(th.danger, 0.85f));
            ui.line(wmin_x + 14.0f * sc, wbtn_h * 0.5f + 2.0f * sc, wmin_x + 26.0f * sc, wbtn_h * 0.5f + 2.0f * sc, 1.5f * sc, h_min ? text : muted);
            const f32 mx0 = wmax_x + 14.0f * sc, my0 = wbtn_h * 0.5f - 5.0f * sc, ms = 11.0f * sc;
            ui.rect_rounded(mx0, my0, ms, ms, 1.5f * sc, Vec4{0, 0, 0, 0}, h_max ? text : muted, 1.4f * sc);
            if (is_maximized) ui.line(mx0 + 2.0f * sc, my0 - 2.5f * sc, mx0 + ms + 2.0f * sc, my0 - 2.5f * sc, 1.2f * sc, h_max ? text : muted);
            const f32 cx0 = wclose_x + 15.0f * sc, cy0 = wbtn_h * 0.5f - 5.0f * sc, cs = 10.0f * sc;
            ui.line(cx0, cy0, cx0 + cs, cy0 + cs, 1.5f * sc, h_cls ? text : muted);
            ui.line(cx0 + cs, cy0, cx0, cy0 + cs, 1.5f * sc, h_cls ? text : muted);
            if (h_min && click_ok) return WindowAction::Minimize;
            if (h_max && click_ok) return WindowAction::ToggleMaximize;
            if (h_cls && click_ok) result = request_project_action(ProjectAction::ExitApp, world);
        }

        if (project_active) {
            const std::string current = "Continue " + current_project_name;
            const f32 cw = std::min(240.0f * sc, width * 0.28f);
            const f32 cx = wmin_x - cw - 14.0f * sc;
            const f32 cy = 11.0f * sc, ch = top_h - 22.0f * sc;
            drag_right = cx - 10.0f * sc;
            const bool hover = hit(cx, cy, cw, ch);
            ui.rect_rounded(cx, cy, cw, ch, 7.0f * sc,
                            hover ? th.card_hover : th.card, hover ? accent : border, 1.0f * sc);
            ui.text(cx + 12.0f * sc, cy + (ch - 12.5f * sc) * 0.5f - 1.0f * sc,
                    renderer::ui_fit_label(ui, current, 12.5f * sc, cw - 24.0f * sc), 12.5f * sc, text);
            if (hover && click_ok) { project_hub = false; return WindowAction::None; }
        }
        // Enable native borderless window dragging across the top bar!
        title_drag_rect = {0.0f, 0.0f, std::max(0.0f, drag_right), top_h};

        // ---- Main Responsive Two-Column Layout ----
        const f32 margin = std::max(24.0f * sc, 18.0f);
        const f32 content_top = top_h + 22.0f * sc;
        const f32 content_bottom = height - 24.0f * sc;
        const f32 content_h = std::max(280.0f * sc, content_bottom - content_top);
        const f32 content_w = width - margin * 2.0f;
        const f32 gap = 18.0f * sc;
        const f32 left_w = std::clamp(content_w * 0.34f, 290.0f * sc, 390.0f * sc);
        const f32 right_w = std::max(300.0f * sc, content_w - left_w - gap);
        const f32 left_x = margin;
        const f32 right_x = left_x + left_w + gap;
        const f32 panel_y = content_top;

        auto hub_panel = [&](f32 hx, f32 hw) {
            ui.rect_shadow(hx, panel_y + 3.0f * sc, hw, content_h, th.radius_lg * sc, 16.0f * sc, renderer::ui_alpha(th.shadow, 0.38f));
            ui.rect_rounded(hx, panel_y, hw, content_h, th.radius_lg * sc, th.panel, border, 1.0f * sc);
        };
        hub_panel(left_x, left_w);
        hub_panel(right_x, right_w);

        // =========================================================================
        // LEFT PANEL: Focused Project Actions (Clipped & Scroll-Safe on any screen!)
        // =========================================================================
        ui.text(left_x + 22.0f * sc, panel_y + 20.0f * sc, "Projects", 17.5f * sc, text);
        ui.text(left_x + 22.0f * sc, panel_y + 46.0f * sc, "Create a project or open an existing workspace", 11.5f * sc, muted);

        const f32 l_list_top = panel_y + 76.0f * sc;
        const f32 l_footer_h = 46.0f * sc;
        const f32 l_list_h = std::max(80.0f * sc, content_h - 76.0f * sc - l_footer_h);
        if (hit(left_x, l_list_top, left_w, l_list_h) && std::abs(input.wheel_delta()) > 1e-4f) {
            hub_left_scroll_ = std::max(0.0f, hub_left_scroll_ - input.wheel_delta() * 36.0f * sc);
        }

        ui.push_clip(left_x + 2.0f * sc, l_list_top, left_w - 4.0f * sc, l_list_h);
        const f32 bx = left_x + 20.0f * sc;
        const f32 bw = left_w - 40.0f * sc;
        const f32 bh = 54.0f * sc;
        const f32 row_gap = 10.0f * sc;
        const f32 by_start = l_list_top + 4.0f * sc - hub_left_scroll_;
        f32 by = by_start;

        auto action_card = [&](std::string_view title, std::string_view subtitle, ProjectAction action, bool primary) {
            if (by + bh >= l_list_top && by <= l_list_top + l_list_h) {
                const bool hover = hit(bx, by, bw, bh) && my >= l_list_top && my <= l_list_top + l_list_h;
                const f32 rad = th.radius_md * sc;
                if (primary) {
                    ui.rect_shadow(bx, by + 2.0f * sc, bw, bh, rad, 10.0f * sc, renderer::ui_alpha(th.shadow, 0.42f));
                    ui.rect_rounded(bx, by, bw, bh, rad, hover ? renderer::ui_shade(th.accent, 0.14f) : th.accent);
                    ui.rect(bx + rad, by + 1.0f * sc, bw - 2.0f * rad, 1.0f * sc, Vec4{1.0f, 1.0f, 1.0f, 0.22f});
                } else {
                    ui.rect_rounded(bx, by, bw, bh, rad, hover ? th.card_hover : th.card,
                                    hover ? th.border_strong : border, 1.0f * sc);
                }
                ui.text(bx + 14.0f * sc, by + 10.0f * sc,
                        renderer::ui_fit_label(ui, title, 13.5f * sc, bw - 28.0f * sc),
                        13.5f * sc, primary ? th.on_accent : text);
                ui.text(bx + 14.0f * sc, by + 30.0f * sc,
                        renderer::ui_fit_label(ui, subtitle, 10.5f * sc, bw - 28.0f * sc),
                        10.5f * sc, primary ? renderer::ui_alpha(th.on_accent, 0.85f) : muted);
                if (hover && click_ok && result == WindowAction::None) {
                    result = request_project_action(action, world);
                }
            }
            by += bh + row_gap;
        };

        action_card("New Project", "Create a new project folder and start scene", ProjectAction::NewEmpty, true);
        action_card("Open Project", "Open an existing NOVA project from disk", ProjectAction::OpenProject, false);
        action_card("Empty Viewport", "Launch directly into an unsaved blank level", ProjectAction::OpenEmptyLevel, false);
        action_card("Empty Level (Pitch Black)", "Total darkness void — zero sky, sun, or ambient light", ProjectAction::OpenPitchBlackEmptyLevel, false);

        const f32 l_content_h = (by - by_start) + 6.0f * sc;
        const f32 l_max_scroll = std::max(0.0f, l_content_h - l_list_h);
        hub_left_scroll_ = std::clamp(hub_left_scroll_, 0.0f, l_max_scroll);
        if (l_max_scroll > 1.0f) {
            const f32 th_bar = std::max(26.0f * sc, l_list_h * (l_list_h / l_content_h));
            const f32 ty_bar = l_list_top + (l_list_h - th_bar) * (hub_left_scroll_ / l_max_scroll);
            ui.rect_rounded(left_x + left_w - 7.0f * sc, ty_bar, 3.5f * sc, th_bar, 2.0f * sc, renderer::ui_alpha(accent, 0.55f));
        }
        ui.pop_clip();

        // Pinned left footer (never overlaps action cards!)
        {
            const f32 fy = panel_y + content_h - l_footer_h;
            ui.rect(left_x + 16.0f * sc, fy, left_w - 32.0f * sc, 1.0f * sc, border);
            const bool hover = hit(bx, fy + 8.0f * sc, 140.0f * sc, 30.0f * sc);
            ui.text(bx + 2.0f * sc, fy + 15.0f * sc, "Exit NOVA Studio", 12.0f * sc, hover ? text : muted);
            if (hover && click_ok && result == WindowAction::None) {
                result = request_project_action(ProjectAction::ExitApp, world);
            }
        }

        // =========================================================================
        // RIGHT PANEL: Tabbed Recent Projects (Searchable) & Templates / Tech Demos
        // =========================================================================
        const f32 rx_in = right_x + 20.0f * sc;
        const f32 rw_in = right_w - 40.0f * sc;
        f32 ry_hdr = panel_y + 18.0f * sc;

        // Tab switcher pills
        {
            const f32 tab_h = 30.0f * sc;
            const std::string t0 = std::format("Recent Projects ({})", recent_projects_.size());
            const std::string t1 = "Templates";
            const f32 t0_w = std::max(145.0f * sc, ui.measure_text(t0, 12.2f * sc) + 28.0f * sc);
            const f32 t1_w = std::max(165.0f * sc, ui.measure_text(t1, 12.2f * sc) + 28.0f * sc);
            auto tab_pill = [&](f32 tx, f32 tw, std::string_view lbl, bool active) -> bool {
                const bool hov = hit(tx, ry_hdr, tw, tab_h);
                ui.rect_rounded(tx, ry_hdr, tw, tab_h, 6.0f * sc,
                                active ? renderer::ui_tint(th.card, accent, 0.24f) : (hov ? th.card_hover : th.well),
                                active ? accent : border, 1.0f * sc);
                const f32 lw = ui.measure_text(lbl, 12.2f * sc);
                ui.text(tx + (tw - lw) * 0.5f, ry_hdr + (tab_h - 12.2f * sc) * 0.5f - 1.0f * sc,
                        lbl, 12.2f * sc, active ? text : muted);
                return hov && click_ok;
            };
            if (tab_pill(rx_in, t0_w, t0, hub_right_tab_ == 0)) { hub_right_tab_ = 0; hub_right_scroll_ = 0.0f; }
            if (tab_pill(rx_in + t0_w + 8.0f * sc, t1_w, t1, hub_right_tab_ == 1)) { hub_right_tab_ = 1; hub_right_scroll_ = 0.0f; }

            if (hub_right_tab_ == 0) {
                const f32 ref_w = 72.0f * sc;
                const f32 ref_x = rx_in + rw_in - ref_w;
                const bool h_ref = hit(ref_x, ry_hdr, ref_w, tab_h);
                ui.rect_rounded(ref_x, ry_hdr, ref_w, tab_h, 6.0f * sc, h_ref ? th.card_hover : th.well, border, 1.0f * sc);
                const f32 rlw = ui.measure_text("Refresh", 11.2f * sc);
                ui.text(ref_x + (ref_w - rlw) * 0.5f, ry_hdr + (tab_h - 11.2f * sc) * 0.5f - 1.0f * sc,
                        "Refresh", 11.2f * sc, h_ref ? text : muted);
                if (h_ref && click_ok) load_recent_projects();
            }
            ry_hdr += tab_h + 14.0f * sc;
        }

        if (hub_right_tab_ == 0) {
            // Search input box for Recent Projects
            (void)hub_uictx.text_input_box(9640u, rx_in, ry_hdr, rw_in, 28.0f * sc,
                                           hub_search_, "Search recent projects...", input, focused_text_id,
                                           true, nullptr, ui_time_sec_);
            ry_hdr += 36.0f * sc;
        }

        const f32 r_list_top = ry_hdr;
        const f32 r_list_h = std::max(80.0f * sc, (panel_y + content_h - 16.0f * sc) - r_list_top);
        if (hit(right_x, r_list_top, right_w, r_list_h) && std::abs(input.wheel_delta()) > 1e-4f) {
            hub_right_scroll_ = std::max(0.0f, hub_right_scroll_ - input.wheel_delta() * 42.0f * sc);
        }

        ui.push_clip(right_x + 2.0f * sc, r_list_top, right_w - 4.0f * sc, r_list_h);
        f32 r_content_h = 0.0f;

        if (hub_right_tab_ == 0) {
            std::string q_low;
            for (unsigned char c : hub_search_) q_low.push_back(static_cast<char>(std::tolower(c)));

            const f32 item_h = 62.0f * sc;
            const f32 item_gap = 8.0f * sc;
            const f32 ry_start = r_list_top + 2.0f * sc - hub_right_scroll_;
            f32 iy = ry_start;
            usize shown = 0;
            std::filesystem::path to_remove{};

            for (const auto& manifest : recent_projects_) {
                std::string name = manifest.parent_path().filename().string();
                if (name.empty()) name = manifest.stem().string();
                const std::string full_dir = manifest.parent_path().string();
                if (!q_low.empty()) {
                    std::string hay = name + " " + full_dir;
                    for (char& c : hay) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    if (hay.find(q_low) == std::string::npos) continue;
                }
                if (iy + item_h >= r_list_top && iy <= r_list_top + r_list_h) {
                    const f32 btn_h = 24.0f * sc;
                    const f32 del_w = 26.0f * sc;
                    const f32 fld_w = 58.0f * sc;
                    const f32 del_x = rx_in + rw_in - del_w - 10.0f * sc;
                    const f32 fld_x = del_x - fld_w - 6.0f * sc;
                    const f32 btn_y = iy + (item_h - btn_h) * 0.5f;

                    const bool h_del = hit(del_x, btn_y, del_w, btn_h) && my >= r_list_top && my <= r_list_top + r_list_h;
                    const bool h_fld = hit(fld_x, btn_y, fld_w, btn_h) && my >= r_list_top && my <= r_list_top + r_list_h;
                    const bool h_card = hit(rx_in, iy, rw_in, item_h) && my >= r_list_top && my <= r_list_top + r_list_h && !h_del && !h_fld;

                    ui.rect_rounded(rx_in, iy, rw_in, item_h, 7.0f * sc,
                                    h_card ? th.card_hover : th.card, h_card ? accent : border, 1.0f * sc);
                    const f32 text_max = std::max(80.0f * sc, fld_x - (rx_in + 14.0f * sc) - 10.0f * sc);
                    ui.text(rx_in + 14.0f * sc, iy + 12.0f * sc,
                            renderer::ui_fit_label(ui, name, 13.5f * sc, text_max), 13.5f * sc, text);
                    ui.text(rx_in + 14.0f * sc, iy + 34.0f * sc,
                            renderer::ui_fit_label(ui, full_dir, 10.5f * sc, text_max), 10.5f * sc, muted);

                    // Folder button
                    ui.rect_rounded(fld_x, btn_y, fld_w, btn_h, 5.0f * sc, h_fld ? th.card_hover : th.well, border, 1.0f * sc);
                    const f32 flw = ui.measure_text("Folder", 10.2f * sc);
                    ui.text(fld_x + (fld_w - flw) * 0.5f, btn_y + (btn_h - 10.2f * sc) * 0.5f - 1.0f * sc,
                            "Folder", 10.2f * sc, h_fld ? text : muted);
                    // Remove button
                    ui.rect_rounded(del_x, btn_y, del_w, btn_h, 5.0f * sc,
                                    h_del ? renderer::ui_alpha(th.danger, 0.28f) : th.well,
                                    h_del ? th.danger : border, 1.0f * sc);
                    const f32 dlw = ui.measure_text("X", 10.2f * sc);
                    ui.text(del_x + (del_w - dlw) * 0.5f, btn_y + (btn_h - 10.2f * sc) * 0.5f - 1.0f * sc,
                            "X", 10.2f * sc, h_del ? th.danger : muted);

                    if (h_fld && click_ok) {
                        open_folder_in_explorer(manifest.parent_path());
                    } else if (h_del && click_ok) {
                        to_remove = manifest;
                    } else if (h_card && click_ok && result == WindowAction::None) {
                        pending_project_path_ = manifest;
                        result = request_project_action(ProjectAction::OpenRecent, world);
                    }
                }
                iy += item_h + item_gap;
                ++shown;
            }
            if (!to_remove.empty()) remove_recent_project(to_remove);

            if (shown == 0) {
                ui.text(rx_in + 4.0f * sc, r_list_top + 14.0f * sc,
                        recent_projects_.empty() ? "No recent projects yet. Create a new project or explore a Tech Demo:"
                                                 : "No recent projects match your search.",
                        12.5f * sc, muted);
                if (recent_projects_.empty()) {
                    const f32 cta_w = 230.0f * sc, cta_h = 34.0f * sc;
                    const bool h_cta = hit(rx_in + 4.0f * sc, r_list_top + 46.0f * sc, cta_w, cta_h);
                    ui.rect_rounded(rx_in + 4.0f * sc, r_list_top + 46.0f * sc, cta_w, cta_h, 6.0f * sc,
                                    h_cta ? th.card_hover : th.card, h_cta ? accent : border, 1.0f * sc);
                    ui.text(rx_in + 18.0f * sc, r_list_top + 56.0f * sc, "Browse Starter Templates ->", 12.0f * sc, text);
                    if (h_cta && click_ok) hub_right_tab_ = 1;
                }
            }
            r_content_h = (iy - ry_start) + 12.0f * sc;
        } else {
            // Tab 1: Templates & Tech Benchmarks in a clean 2-column card grid!
            struct HubTemplate {
                const char* badge;
                Vec4 badge_col;
                const char* title;
                const char* desc;
                ProjectAction action;
            };
            const HubTemplate kTemplates[] = {
                {"LUXURY RT",   Vec4{0.92f, 0.44f, 0.68f, 1.0f}, "ROSE De mai Showcase", "Path-traced crystal glass, sloshing perfume & softboxes.", ProjectAction::OpenRoseDeMaiShowcase},
                {"DARK VOID",   Vec4{0.46f, 0.50f, 0.60f, 1.0f}, "Empty Level (Pitch Black)", "Total darkness with zero lighting — build your own light rig.", ProjectAction::OpenPitchBlackEmptyLevel},
                {"TEMPLATE",    accent,      "Open World Starter",         "New project with outdoor terrain, buildings & lighting.", ProjectAction::NewVillage},
                {"SHOWCASE",    accent,      "3D Tech Showcase",           "Full RT lighting, Smart Actors, AI, Physics & Audio.",    ProjectAction::OpenTechShowcaseDemo},
                {"PHYSICS",     th.warning,  "Destruction Arena",          "Real-time Voronoi fracture, blasts & dynamic debris.",    ProjectAction::OpenFractureArena},
                {"LOOKDEV",     th.positive, "Lighting & Water Studio",    "4K PBR materials, ocean simulation & ray-traced GI.",     ProjectAction::OpenShaderBenchmark},
                {"LOOKDEV",     accent,      "Night PBR Studio",           "Moonlight surface roughness, POM & micro-normal test.",   ProjectAction::OpenLimestoneFloor},
                {"GI STUDIO",   th.positive, "Grey-Box GI Level",          "Neutral clay environment for pure GI & lighting work.",   ProjectAction::OpenClayGi},
            };

            const int cols = (rw_in >= 480.0f * sc) ? 2 : 1;
            const f32 cg = 12.0f * sc;
            const f32 cw = (rw_in - static_cast<f32>(cols - 1) * cg) / static_cast<f32>(cols);
            const f32 ch = 96.0f * sc;
            const f32 ry_start = r_list_top + 2.0f * sc - hub_right_scroll_;

            for (usize i = 0; i < std::size(kTemplates); ++i) {
                const auto& tpl = kTemplates[i];
                const int col = static_cast<int>(i) % cols;
                const int row = static_cast<int>(i) / cols;
                const f32 kx = rx_in + static_cast<f32>(col) * (cw + cg);
                const f32 ky = ry_start + static_cast<f32>(row) * (ch + cg);
                if (ky + ch >= r_list_top && ky <= r_list_top + r_list_h) {
                    const bool hov = hit(kx, ky, cw, ch) && my >= r_list_top && my <= r_list_top + r_list_h;
                    ui.rect_rounded(kx, ky, cw, ch, 8.0f * sc,
                                    hov ? th.card_hover : th.card, hov ? tpl.badge_col : border, 1.0f * sc);
                    // Category pill badge
                    const f32 bw_p = ui.measure_text(tpl.badge, 9.2f * sc) + 14.0f * sc;
                    ui.rect_rounded(kx + 12.0f * sc, ky + 11.0f * sc, bw_p, 18.0f * sc, 4.0f * sc,
                                    renderer::ui_tint(th.well, tpl.badge_col, 0.24f),
                                    renderer::ui_alpha(tpl.badge_col, 0.6f), 1.0f * sc);
                    ui.text(kx + 19.0f * sc, ky + 15.0f * sc, tpl.badge, 9.2f * sc, tpl.badge_col);
                    ui.text(kx + 12.0f * sc, ky + 36.0f * sc,
                            renderer::ui_fit_label(ui, tpl.title, 13.5f * sc, cw - 24.0f * sc), 13.5f * sc, text);
                    ui.text(kx + 12.0f * sc, ky + 59.0f * sc,
                            renderer::ui_fit_label(ui, tpl.desc, 10.6f * sc, cw - 24.0f * sc), 10.6f * sc, muted);
                    if (hov && click_ok && result == WindowAction::None) {
                        result = request_project_action(tpl.action, world);
                    }
                }
            }
            const int rows = (static_cast<int>(std::size(kTemplates)) + cols - 1) / cols;
            r_content_h = static_cast<f32>(rows) * (ch + cg) + 12.0f * sc;
        }

        const f32 r_max_scroll = std::max(0.0f, r_content_h - r_list_h);
        hub_right_scroll_ = std::clamp(hub_right_scroll_, 0.0f, r_max_scroll);
        if (r_max_scroll > 1.0f) {
            const f32 th_bar = std::max(26.0f * sc, r_list_h * (r_list_h / r_content_h));
            const f32 ty_bar = r_list_top + (r_list_h - th_bar) * (hub_right_scroll_ / r_max_scroll);
            ui.rect_rounded(right_x + right_w - 7.0f * sc, ty_bar, 3.5f * sc, th_bar, 2.0f * sc, renderer::ui_alpha(accent, 0.55f));
        }
        ui.pop_clip();

        if (show_exit_dialog_) result = draw_exit_confirmation(ui, world, width, height, sc, mx, my, lmb_press);
        return result;
    }

    struct QueuedImport {
        std::filesystem::path path;
        Vec3 spawn_pos{0, 0, 0};
        f32 scale_override = 0.0f;
        ImportScaleMode scale_mode = ImportScaleMode::Smart;
        bool has_saved_state = false;
        Vec3 saved_rot{0, 0, 0};
        Vec3 saved_scale{1, 1, 1};
        bool saved_visible = true;
        bool saved_locked = false;
        u64 saved_slice_mask = ~0ull;
        Vec2 saved_uv_tile{1.0f, 1.0f};
        Vec2 saved_uv_offset{0.0f, 0.0f};
        f32 saved_uv_rotation = 0.0f;
        f32 saved_pom = 0.0f;
        f32 saved_native_inv = 1.0f;
        bool saved_world_lock = false;
        bool saved_two_sided = false;
        bool saved_casts_shadow = true;
        bool saved_collider = true;
        std::string saved_script_path{};
        bool saved_script_enabled = true;
        bool saved_script_run_in_editor = false;
        u64 saved_guid = 0;
        std::string saved_name{};
        SmartActorData saved_smart{};
        bool package_into_vfs = false;
    };
    struct AsyncImportJob {
        enum class Phase : u8 { CpuLoading, GpuMaterials, GpuMeshes, GpuTextureStream };
        std::filesystem::path path;
        std::string filename;
        Vec3 spawn_pos{0, 0, 0};
        f32 scale_override = 0.0f;
        ImportScaleMode scale_mode = ImportScaleMode::Smart;
        bool package_into_vfs = false;
        bool has_saved_state = false;
        Vec3 saved_rot{0, 0, 0};
        Vec3 saved_scale{1, 1, 1};
        bool saved_visible = true;
        bool saved_locked = false;
        u64 saved_slice_mask = ~0ull;
        Vec2 saved_uv_tile{1.0f, 1.0f};
        Vec2 saved_uv_offset{0.0f, 0.0f};
        f32 saved_uv_rotation = 0.0f;
        f32 saved_pom = 0.0f;
        f32 saved_native_inv = 1.0f;
        bool saved_world_lock = false;
        bool saved_two_sided = false;
        bool saved_casts_shadow = true;
        bool saved_collider = true;
        std::string saved_script_path{};
        bool saved_script_enabled = true;
        bool saved_script_run_in_editor = false;
        u64 saved_guid = 0;
        std::string saved_name{};
        SmartActorData saved_smart{};
        std::chrono::steady_clock::time_point t_start;

        std::atomic<f32> progress{0.0f};
        std::atomic<bool> cpu_done{false};
        std::atomic<bool> cpu_ok{false};
        std::atomic<bool> cancel{false};
        mutable std::mutex status_mtx;
        std::string stage_text = "HYPER-FORGE: Initializing...";
        std::string error_text;
        std::thread worker;
        renderer::GlbHyperStream hyper_stream;

        renderer::ModelData model;
        std::vector<renderer::MaterialData> mat_descriptors;
        std::vector<std::vector<renderer::MeshLod>> lods;
        bool use_vgeo = false;
        bool vgeo_cache_hit = false;
        renderer::VGeoAsset vgeo_asset;
        std::vector<Vec3> prim_mins;
        std::vector<Vec3> prim_maxs;
        Vec3 bsize{0, 0, 0};
        f32 auto_scale = 1.0f;
        usize orig_prims = 0;
        usize total_verts = 0;
        usize total_tris = 0;
        usize tex_count = 0;
        usize vgeo_clusters_drawn_meta = 0;
        usize vgeo_slices_meta = 0;
        u32 streamed_tex_uploaded = 0;
        f64 ttff_secs = 0.0;
        bool dma_captured = false;
        rhi::UploadTelemetry dma_start{};
        rhi::UploadTelemetry dma_now{};

        Phase phase = Phase::CpuLoading;
        std::vector<renderer::MaterialId> uploaded_materials;
        std::vector<bool> double_sided;
        renderer::MaterialId default_material;
        std::vector<CraftEntity> pending_entities;
        usize next_mesh = 0;
        u32 group_id = 0;

        void set_stage(std::string s) {
            std::lock_guard<std::mutex> lk(status_mtx);
            stage_text = std::move(s);
        }
        std::string get_stage() const {
            std::lock_guard<std::mutex> lk(status_mtx);
            return stage_text;
        }
    };

    void start_next_async_import() {
        if (import_job_ || import_queue_.empty()) return;
        QueuedImport req = std::move(import_queue_.front());
        import_queue_.erase(import_queue_.begin());

        auto job = std::make_unique<AsyncImportJob>();
        job->path = req.path;
        job->filename = req.path.filename().string();
        job->spawn_pos = req.spawn_pos;
        job->scale_override = req.scale_override;
        job->scale_mode = req.scale_mode;
        job->package_into_vfs = req.package_into_vfs;
        job->has_saved_state = req.has_saved_state;
        job->saved_rot = req.saved_rot;
        job->saved_scale = req.saved_scale;
        job->saved_visible = req.saved_visible;
        job->saved_locked = req.saved_locked;
        job->saved_slice_mask = req.saved_slice_mask;
        job->saved_uv_tile = req.saved_uv_tile;
        job->saved_uv_offset = req.saved_uv_offset;
        job->saved_uv_rotation = req.saved_uv_rotation;
        job->saved_pom = req.saved_pom;
        job->saved_native_inv = req.saved_native_inv;
        job->saved_world_lock = req.saved_world_lock;
        job->saved_two_sided = req.saved_two_sided;
        job->saved_casts_shadow = req.saved_casts_shadow;
        job->saved_collider = req.saved_collider;
        job->saved_script_path = req.saved_script_path;
        job->saved_script_enabled = req.saved_script_enabled;
        job->saved_script_run_in_editor = req.saved_script_run_in_editor;
        job->saved_guid = req.saved_guid;
        job->saved_name = req.saved_name;
        job->saved_smart = req.saved_smart;
        job->t_start = std::chrono::steady_clock::now();
        job->set_stage("Parsing GLB file...");
        AsyncImportJob* j = job.get();
        editor::AssetVfs* vfs_ptr = &asset_vfs_;

        j->worker = std::thread([j, vfs_ptr] {
            try {
            // 0) Background VFS Packaging (keeps main thread 100% responsive even for multi-GB external GLBs!)
            if (j->package_into_vfs && vfs_ptr != nullptr) {
                j->set_stage("HYPER-FORGE: Packaging into Assets...");
                j->progress.store(0.02f, std::memory_order_relaxed);
                try {
                    const std::array<std::filesystem::path, 1> one{j->path};
                    const auto imported = vfs_ptr->import_files_into("", one, true);
                    if (!imported.empty()) {
                        j->path = imported.front().is_absolute()
                                      ? imported.front()
                                      : (vfs_ptr->root() / imported.front());
                    }
                } catch (...) {
                }
                if (j->cancel.load(std::memory_order_relaxed)) {
                    j->cpu_ok.store(false, std::memory_order_relaxed);
                    j->cpu_done.store(true, std::memory_order_release);
                    return;
                }
            }

            // 1) INSTANT .VGEO CACHE SHORT-CIRCUIT:
            // If a matching .vgeo cache exists on disk, SKIP vertex/index/tangent extraction COMPLETELY
            // (~50-150 ms total instead of 5-15s!) and launch JSON metadata + texture streaming in parallel!
            {
                std::error_code ec;
                const u64 src_size = std::filesystem::file_size(j->path, ec);
                const auto ftime = std::filesystem::last_write_time(j->path, ec);
                const i64 src_mtime = static_cast<i64>(ftime.time_since_epoch().count());
                std::filesystem::path cache_path = j->path;
                cache_path += ".vgeo";
                renderer::VGeoCacheInfo ci{};
                if (!ec && renderer::peek_vgeo_cache_info(cache_path, src_size, src_mtime, ci)) {
                    const Vec3 csize{ci.bounds_max.x - ci.bounds_min.x,
                                     ci.bounds_max.y - ci.bounds_min.y,
                                     ci.bounds_max.z - ci.bounds_min.z};
                    const f32 orig_max_dim = std::max({csize.x, csize.y, csize.z, 1e-4f}) / ci.scale_fingerprint;
                    const f32 expected_scale = compute_import_scale(orig_max_dim, j->scale_mode, j->scale_override);
                    if (std::fabs(expected_scale - ci.scale_fingerprint) <= 1e-4f) {
                        j->set_stage("HYPER-FORGE: Instant .vgeo cache hit! Streaming materials & textures...");
                        j->progress.store(0.15f, std::memory_order_relaxed);
                        // Launch JSON/materials + textures immediately while skipping heavy geometry extraction!
                        j->hyper_stream.start(
                            j->path, /*max_texture_dim=*/4096,
                            {}, &j->cancel, /*skip_geometry=*/true, /*defer_textures=*/false);
                        const bool loaded = renderer::load_vgeo_cache(
                            cache_path, src_size, src_mtime, ci.scale_fingerprint, j->vgeo_asset);
                        while (!j->hyper_stream.geometry_ready() && !j->hyper_stream.failed()) {
                            if (j->cancel.load(std::memory_order_relaxed)) {
                                j->hyper_stream.stop();
                                j->cpu_ok.store(false, std::memory_order_relaxed);
                                j->cpu_done.store(true, std::memory_order_release);
                                return;
                            }
                            std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        }
                        if (loaded && !j->hyper_stream.failed() && !j->vgeo_asset.clusters.empty() &&
                            !j->cancel.load(std::memory_order_relaxed)) {
                            renderer::ModelData meta = j->hyper_stream.take_geometry();
                            j->vgeo_cache_hit = true;
                            j->use_vgeo = true;
                            j->auto_scale = ci.scale_fingerprint;
                            j->bsize = {csize.x / ci.scale_fingerprint, csize.y / ci.scale_fingerprint,
                                        csize.z / ci.scale_fingerprint};
                            j->tex_count = j->hyper_stream.stats().total_textures;
                            j->total_verts = j->vgeo_asset.vertices.size();
                            j->total_tris = j->vgeo_asset.leaf_triangles;
                            j->model = std::move(meta);
                            j->progress.store(0.60f, std::memory_order_relaxed);
                            j->set_stage(std::format("HYPER-FORGE: Instant .vgeo cache ({} clusters, L0..L{})!",
                                                     j->vgeo_asset.clusters.size(), j->vgeo_asset.max_level));
                            j->cpu_ok.store(true, std::memory_order_relaxed);
                            j->cpu_done.store(true, std::memory_order_release);
                            return;
                        }
                        // Fallback cleanly to full parse if cache read unexpectedly failed
                        j->hyper_stream.stop();
                        j->vgeo_asset = {};
                    }
                }
            }

            // NOVA HYPER-FORGE Lane 0: Zero-Copy MMAP + Multi-Core Geometry Extraction!
            // Defer Lane 1 texture decoding until VGEO cooking completes so 100% of CPU cores & L3 cache
            // focus on bringing the 3D model live to the viewport without RAM/CPU thrashing!
            j->hyper_stream.start(
                j->path, /*max_texture_dim=*/4096,
                [j](f32 p, std::string_view st) {
                    j->progress.store(std::clamp(p, 0.0f, 1.0f) * 0.34f, std::memory_order_relaxed);
                    j->set_stage(std::string(st));
                },
                &j->cancel, /*skip_geometry=*/false, /*defer_textures=*/true);

            while (!j->hyper_stream.geometry_ready() && !j->hyper_stream.failed()) {
                if (j->cancel.load(std::memory_order_relaxed)) {
                    j->hyper_stream.stop();
                    j->cpu_ok.store(false, std::memory_order_relaxed);
                    j->cpu_done.store(true, std::memory_order_release);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (j->cancel.load(std::memory_order_relaxed) || j->hyper_stream.failed()) {
                j->error_text = j->hyper_stream.error();
                j->hyper_stream.stop();
                j->cpu_ok.store(false, std::memory_order_relaxed);
                j->cpu_done.store(true, std::memory_order_release);
                return;
            }
            renderer::ModelData model = j->hyper_stream.take_geometry();
            j->orig_prims = model.primitives.size();
            j->tex_count = j->hyper_stream.stats().total_textures;
            const Vec3 bmin = model.bounds_min;
            const Vec3 bmax = model.bounds_max;
            j->bsize = {bmax.x - bmin.x, bmax.y - bmin.y, bmax.z - bmin.z};
            const Vec3 bcenter{(bmin.x + bmax.x) * 0.5f, bmin.y, (bmin.z + bmax.z) * 0.5f};
            const f32 max_dim = std::max({j->bsize.x, j->bsize.y, j->bsize.z, 1e-4f});
            j->auto_scale = compute_import_scale(max_dim, j->scale_mode, j->scale_override);
            const Mat4 norm_xf = math::scale({j->auto_scale, j->auto_scale, j->auto_scale})
                               * math::translate({-bcenter.x, -bcenter.y, -bcenter.z});

            // Auto-detect dense meshes (>= 40k tris) -> NOVA VGEO Cluster-DAG + instant .vgeo disk cache!
            usize raw_total_tris = 0;
            for (const auto& prim : model.primitives) {
                if (!prim.mesh.vertices.empty() && prim.mesh.indices.size() >= 3) {
                    raw_total_tris += prim.mesh.indices.size() / 3;
                }
            }
            if (raw_total_tris >= 40000) {
                std::error_code ec;
                const u64 src_size = std::filesystem::file_size(j->path, ec);
                const auto ftime = std::filesystem::last_write_time(j->path, ec);
                const i64 src_mtime = static_cast<i64>(ftime.time_since_epoch().count());
                std::filesystem::path cache_path = j->path;
                cache_path += ".vgeo";

                j->set_stage("HYPER-FORGE: Checking .vgeo cache...");
                j->progress.store(0.36f, std::memory_order_relaxed);
                if (renderer::load_vgeo_cache(cache_path, src_size, src_mtime, j->auto_scale, j->vgeo_asset)) {
                    j->vgeo_cache_hit = true;
                    std::vector<renderer::ModelPrimitive>().swap(model.primitives);
                    j->hyper_stream.start_texture_streaming();
                    j->set_stage(std::format("HYPER-FORGE: Instant .vgeo cache ({} clusters, L0..L{})!",
                                             j->vgeo_asset.clusters.size(), j->vgeo_asset.max_level));
                    j->progress.store(0.60f, std::memory_order_relaxed);
                } else {
                    j->vgeo_asset = renderer::cook_vgeo(
                        model, norm_xf,
                        [j](f32 p, std::string_view st) {
                            j->progress.store(0.36f + 0.24f * std::clamp(p, 0.0f, 1.0f), std::memory_order_relaxed);
                            j->set_stage(std::string("HYPER-FORGE: ") + std::string(st));
                        },
                        &j->cancel);
                    if (!j->cancel.load(std::memory_order_relaxed) && !j->vgeo_asset.clusters.empty()) {
                        // Unleash multi-core texture decoding NOW while writing the 4MB-buffered .vgeo cache!
                        j->hyper_stream.start_texture_streaming();
                        j->set_stage("HYPER-FORGE: Saving .vgeo cache...");
                        j->progress.store(0.60f, std::memory_order_relaxed);
                        (void)renderer::save_vgeo_cache(cache_path, src_size, src_mtime, j->auto_scale, j->vgeo_asset);
                    }
                }
                if (j->cancel.load(std::memory_order_relaxed)) {
                    j->cpu_ok.store(false, std::memory_order_relaxed);
                    j->cpu_done.store(true, std::memory_order_release);
                    return;
                }
                if (!j->vgeo_asset.clusters.empty()) {
                    j->use_vgeo = true;
                    j->total_verts = j->vgeo_asset.vertices.size();
                    j->total_tris = j->vgeo_asset.leaf_triangles;
                    j->model = std::move(model);
                    j->cpu_ok.store(true, std::memory_order_relaxed);
                    j->cpu_done.store(true, std::memory_order_release);
                    return;
                }
            }

            // Small mesh (< 40k tris): unleash background texture decoding right away!
            j->hyper_stream.start_texture_streaming();

            // Auto-Spatial Clustering + Material Merging on background thread (small meshes < 40k tris)
            j->set_stage("Spatial clustering & optimizing geometry...");
            std::unordered_map<i32, usize> mat_tris;
            for (const auto& prim : model.primitives) {
                if (!prim.mesh.vertices.empty() && prim.mesh.indices.size() >= 3) {
                    mat_tris[prim.material] += prim.mesh.indices.size() / 3;
                }
            }
            const Vec3 nbmin = math::transform_point(norm_xf, bmin);
            const Vec3 nbmax = math::transform_point(norm_xf, bmax);
            const f32 nx_span = std::max(nbmax.x - nbmin.x, 1e-4f);
            const f32 nz_span = std::max(nbmax.z - nbmin.z, 1e-4f);

            constexpr usize kMaxBatchVerts = 250000;
            std::vector<renderer::ModelPrimitive> merged;
            std::unordered_map<u64, usize> active_batch;
            auto batch_key = [](i32 mat, u32 cx_i, u32 cz_i) -> u64 {
                return (static_cast<u64>(static_cast<u32>(mat + 1)) << 16u) |
                       ((cx_i & 0xFFu) << 8u) | (cz_i & 0xFFu);
            };
            auto open_batch = [&](i32 mat, u64 key) -> usize {
                const usize bi = merged.size();
                renderer::ModelPrimitive batch;
                batch.material = mat;
                batch.transform = Mat4::identity();
                merged.push_back(std::move(batch));
                j->prim_mins.push_back({1e9f, 1e9f, 1e9f});
                j->prim_maxs.push_back({-1e9f, -1e9f, -1e9f});
                active_batch[key] = bi;
                return bi;
            };

            const usize p_total = std::max<usize>(1, model.primitives.size());
            for (usize pi = 0; pi < model.primitives.size(); ++pi) {
                if (j->cancel.load(std::memory_order_relaxed)) {
                    j->cpu_ok.store(false, std::memory_order_relaxed);
                    j->cpu_done.store(true, std::memory_order_release);
                    return;
                }
                if ((pi & 15u) == 0u) {
                    j->progress.store(0.42f + 0.16f * (static_cast<f32>(pi) / static_cast<f32>(p_total)),
                                      std::memory_order_relaxed);
                }
                auto& prim = model.primitives[pi];
                if (prim.mesh.vertices.empty() || prim.mesh.indices.size() < 3) {
                    std::vector<renderer::Vertex>().swap(prim.mesh.vertices);
                    std::vector<u32>().swap(prim.mesh.indices);
                    continue;
                }
                const Mat4 full_xf = norm_xf * prim.transform;
                const Vec3 cx{full_xf.m[0][0], full_xf.m[0][1], full_xf.m[0][2]};
                const Vec3 cy{full_xf.m[1][0], full_xf.m[1][1], full_xf.m[1][2]};
                const Vec3 cz{full_xf.m[2][0], full_xf.m[2][1], full_xf.m[2][2]};
                const f32 det3 = math::dot(cx, math::cross(cy, cz));

                Vec3 lmin{1e9f, 1e9f, 1e9f}, lmax{-1e9f, -1e9f, -1e9f};
                for (auto& v : prim.mesh.vertices) {
                    v.position = math::transform_point(full_xf, v.position);
                    const Vec3 nrm = math::transform_normal(full_xf, v.normal);
                    const f32 nlen = math::length(nrm);
                    v.normal = nlen > 1e-8f ? (nrm * (1.0f / nlen)) : Vec3{0.0f, 1.0f, 0.0f};
                    const Vec3 tv{v.tangent.x, v.tangent.y, v.tangent.z};
                    if (math::dot(tv, tv) > 1e-10f) {
                        Vec3 tt{cx.x * tv.x + cy.x * tv.y + cz.x * tv.z,
                                cx.y * tv.x + cy.y * tv.y + cz.y * tv.z,
                                cx.z * tv.x + cy.z * tv.y + cz.z * tv.z};
                        tt = tt - v.normal * math::dot(v.normal, tt);
                        const f32 tlen = math::length(tt);
                        if (tlen > 1e-8f) {
                            tt = tt * (1.0f / tlen);
                            v.tangent = {tt.x, tt.y, tt.z, det3 < 0.0f ? -v.tangent.w : v.tangent.w};
                        }
                    }
                    lmin = {std::min(lmin.x, v.position.x), std::min(lmin.y, v.position.y), std::min(lmin.z, v.position.z)};
                    lmax = {std::max(lmax.x, v.position.x), std::max(lmax.y, v.position.y), std::max(lmax.z, v.position.z)};
                }
                if (det3 < 0.0f) {
                    for (usize k = 0; k + 2 < prim.mesh.indices.size(); k += 3) {
                        std::swap(prim.mesh.indices[k + 1], prim.mesh.indices[k + 2]);
                    }
                }

                const usize m_tris = mat_tris[prim.material];
                const u32 grid_n = m_tris > 15000
                    ? static_cast<u32>(std::clamp(static_cast<int>(std::ceil(std::sqrt(static_cast<f64>(m_tris) / 14000.0))), 2, 6))
                    : 1u;
                const usize p_tris = prim.mesh.indices.size() / 3;
                const bool split_by_triangle =
                    grid_n > 1 && p_tris > 20000 &&
                    ((lmax.x - lmin.x) > nx_span * 0.30f || (lmax.z - lmin.z) > nz_span * 0.30f);

                if (!split_by_triangle) {
                    const f32 mid_x = (lmin.x + lmax.x) * 0.5f;
                    const f32 mid_z = (lmin.z + lmax.z) * 0.5f;
                    const u32 cell_x = grid_n > 1
                        ? static_cast<u32>(std::clamp(static_cast<int>((mid_x - nbmin.x) / nx_span * static_cast<f32>(grid_n)), 0, static_cast<int>(grid_n) - 1))
                        : 0u;
                    const u32 cell_z = grid_n > 1
                        ? static_cast<u32>(std::clamp(static_cast<int>((mid_z - nbmin.z) / nz_span * static_cast<f32>(grid_n)), 0, static_cast<int>(grid_n) - 1))
                        : 0u;
                    const u64 key = batch_key(prim.material, cell_x, cell_z);
                    usize bi = 0;
                    auto it = active_batch.find(key);
                    if (it != active_batch.end() &&
                        merged[it->second].mesh.vertices.size() + prim.mesh.vertices.size() <= kMaxBatchVerts) {
                        bi = it->second;
                    } else {
                        bi = open_batch(prim.material, key);
                    }
                    auto& dst_mesh = merged[bi].mesh;
                    const u32 base_vertex = static_cast<u32>(dst_mesh.vertices.size());
                    dst_mesh.vertices.insert(dst_mesh.vertices.end(), prim.mesh.vertices.begin(), prim.mesh.vertices.end());
                    dst_mesh.indices.reserve(dst_mesh.indices.size() + prim.mesh.indices.size());
                    for (u32 idx : prim.mesh.indices) dst_mesh.indices.push_back(base_vertex + idx);
                    Vec3& pmin = j->prim_mins[bi];
                    Vec3& pmax = j->prim_maxs[bi];
                    pmin = {std::min(pmin.x, lmin.x), std::min(pmin.y, lmin.y), std::min(pmin.z, lmin.z)};
                    pmax = {std::max(pmax.x, lmax.x), std::max(pmax.y, lmax.y), std::max(pmax.z, lmax.z)};
                    j->total_verts += prim.mesh.vertices.size();
                    j->total_tris += p_tris;
                } else {
                    const u32 cell_count = grid_n * grid_n;
                    std::vector<std::vector<u32>> cell_tris(cell_count);
                    for (usize t = 0; t < p_tris; ++t) {
                        const u32 i0 = prim.mesh.indices[t * 3 + 0];
                        const u32 i1 = prim.mesh.indices[t * 3 + 1];
                        const u32 i2 = prim.mesh.indices[t * 3 + 2];
                        const Vec3& a = prim.mesh.vertices[i0].position;
                        const Vec3& b = prim.mesh.vertices[i1].position;
                        const Vec3& c = prim.mesh.vertices[i2].position;
                        const f32 tx = (a.x + b.x + c.x) * (1.0f / 3.0f);
                        const f32 tz = (a.z + b.z + c.z) * (1.0f / 3.0f);
                        const u32 cx_i = static_cast<u32>(std::clamp(static_cast<int>((tx - nbmin.x) / nx_span * static_cast<f32>(grid_n)), 0, static_cast<int>(grid_n) - 1));
                        const u32 cz_i = static_cast<u32>(std::clamp(static_cast<int>((tz - nbmin.z) / nz_span * static_cast<f32>(grid_n)), 0, static_cast<int>(grid_n) - 1));
                        auto& dst = cell_tris[cz_i * grid_n + cx_i];
                        dst.push_back(i0); dst.push_back(i1); dst.push_back(i2);
                    }
                    std::vector<u32> remap(prim.mesh.vertices.size(), ~0u);
                    std::vector<u32> touched;
                    for (u32 cz_i = 0; cz_i < grid_n; ++cz_i) {
                        for (u32 cx_i = 0; cx_i < grid_n; ++cx_i) {
                            const auto& tris = cell_tris[cz_i * grid_n + cx_i];
                            if (tris.empty()) continue;
                            const u64 key = batch_key(prim.material, cx_i, cz_i);
                            usize bi = 0;
                            auto it = active_batch.find(key);
                            if (it != active_batch.end() &&
                                merged[it->second].mesh.vertices.size() + tris.size() <= kMaxBatchVerts) {
                                bi = it->second;
                            } else {
                                bi = open_batch(prim.material, key);
                            }
                            auto& dst_mesh = merged[bi].mesh;
                            Vec3& pmin = j->prim_mins[bi];
                            Vec3& pmax = j->prim_maxs[bi];
                            dst_mesh.indices.reserve(dst_mesh.indices.size() + tris.size());
                            touched.clear();
                            for (u32 src_i : tris) {
                                u32 mapped = remap[src_i];
                                if (mapped == ~0u) {
                                    mapped = static_cast<u32>(dst_mesh.vertices.size());
                                    remap[src_i] = mapped;
                                    touched.push_back(src_i);
                                    const auto& v = prim.mesh.vertices[src_i];
                                    dst_mesh.vertices.push_back(v);
                                    pmin = {std::min(pmin.x, v.position.x), std::min(pmin.y, v.position.y), std::min(pmin.z, v.position.z)};
                                    pmax = {std::max(pmax.x, v.position.x), std::max(pmax.y, v.position.y), std::max(pmax.z, v.position.z)};
                                    ++j->total_verts;
                                }
                                dst_mesh.indices.push_back(mapped);
                            }
                            for (u32 src_i : touched) remap[src_i] = ~0u;
                            j->total_tris += tris.size() / 3;
                        }
                    }
                }
                std::vector<renderer::Vertex>().swap(prim.mesh.vertices);
                std::vector<u32>().swap(prim.mesh.indices);
            }
            model.primitives = std::move(merged);

            // Parallel multi-core QEM Auto-LOD generation on background worker pool
            const usize clusters = model.primitives.size();
            j->lods.resize(clusters);
            j->set_stage(std::format("Generating Auto-LODs (0 / {} clusters)...", clusters));
            if (clusters > 0) {
                const u32 hw = std::max(1u, std::thread::hardware_concurrency());
                const u32 workers = std::min<u32>({hw, 8u, static_cast<u32>(clusters)});
                std::atomic<usize> next_c{0};
                std::atomic<usize> done_c{0};
                std::vector<std::thread> pool;
                pool.reserve(workers);
                for (u32 w = 0; w < workers; ++w) {
                    pool.emplace_back([&, w] {
                        try {
                            while (!j->cancel.load(std::memory_order_relaxed)) {
                                const usize idx = next_c.fetch_add(1, std::memory_order_relaxed);
                                if (idx >= clusters) break;
                                if (model.primitives[idx].mesh.indices.size() / 3 >= 600) {
                                    j->lods[idx] = renderer::generate_mesh_lods(model.primitives[idx].mesh, 600);
                                }
                                const usize d = done_c.fetch_add(1, std::memory_order_relaxed) + 1;
                                if (w == 0 || d == clusters) {
                                    j->progress.store(0.58f + 0.22f * (static_cast<f32>(d) / static_cast<f32>(clusters)),
                                                      std::memory_order_relaxed);
                                    j->set_stage(std::format("Generating Auto-LODs ({} / {} clusters)...", d, clusters));
                                }
                            }
                        } catch (...) {
                            j->cancel.store(true, std::memory_order_relaxed);
                        }
                    });
                }
                for (auto& th : pool) th.join();
            }

            if (j->cancel.load(std::memory_order_relaxed)) {
                j->cpu_ok.store(false, std::memory_order_relaxed);
                j->cpu_done.store(true, std::memory_order_release);
                return;
            }
            j->model = std::move(model);
            j->cpu_ok.store(true, std::memory_order_relaxed);
            j->cpu_done.store(true, std::memory_order_release);
            } catch (const std::exception& e) {
                j->error_text = std::string("Async import failed: ") + e.what();
                j->hyper_stream.stop();
                j->vgeo_asset = {};
                j->cpu_ok.store(false, std::memory_order_relaxed);
                j->cpu_done.store(true, std::memory_order_release);
            } catch (...) {
                j->error_text = "Async import failed (unknown exception)";
                j->hyper_stream.stop();
                j->vgeo_asset = {};
                j->cpu_ok.store(false, std::memory_order_relaxed);
                j->cpu_done.store(true, std::memory_order_release);
            }
        });

        import_job_ = std::move(job);
    }

    void record_task(std::string filename, std::string status, std::string detail, f64 secs, bool ok) {
        task_history_.insert(task_history_.begin(), {std::move(filename), std::move(status), std::move(detail), secs, ok});
        if (task_history_.size() > 24) task_history_.resize(24);
    }

    void remember_recent_file(const std::filesystem::path& p, usize tris) {
        for (auto& rf : recent_files_) {
            if (rf.path == p) {
                rf.tris = tris;
                return;
            }
        }
        recent_files_.insert(recent_files_.begin(), {p, p.filename().string(), tris});
        if (recent_files_.size() > 12) recent_files_.resize(12);
    }

    void draw_import_progress_bar(renderer::UiOverlay& ui, u32 sw, u32 sh, f32 sc,
                                  f32 mx = -1.0f, f32 my = -1.0f, bool lmb_press = false) {
        if (!import_job_) return;
        const f32 W = static_cast<f32>(sw);
        const f32 H = static_cast<f32>(sh);
        const f32 prog = std::clamp(import_job_->progress.load(std::memory_order_relaxed), 0.0f, 1.0f);
        const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - import_job_->t_start).count();
        const std::string stage = import_job_->get_stage();
        const renderer::HyperForgeStats hf = import_job_->hyper_stream.stats();
        const bool is_live = (import_job_->phase == AsyncImportJob::Phase::GpuTextureStream);

        const f32 card_w = std::min(585.0f * sc, W - 40.0f * sc);
        const f32 card_h = 104.0f * sc;
        const f32 cx = (W - card_w) * 0.5f;
        const f32 cy = H - 160.0f * sc;

        const renderer::UiTheme& th = renderer::kNovaStudioTheme;
        const Vec4 col_live{0.20f, 0.86f, 0.55f, 1.0f};
        const Vec4 dot_col = is_live ? col_live : th.accent;
        ui.rect_shadow(cx, cy + 6.0f * sc, card_w, card_h, th.radius_lg * sc, 24.0f * sc, renderer::ui_alpha(th.shadow, 0.58f));
        ui.rect_rounded(cx, cy, card_w, card_h, th.radius_lg * sc, th.card,
                        is_live ? renderer::ui_alpha(col_live, 0.55f) : th.border_strong, 1.0f * sc);

        // Pulsing status dot + HYPER-FORGE title + elapsed time + percentage + clickable Cancel pill!
        const f32 pulse = 0.55f + 0.45f * std::sin(static_cast<f32>(secs) * 6.0f);
        ui.circle_filled(cx + 20.0f * sc, cy + 20.0f * sc, 5.0f * sc, renderer::ui_alpha(dot_col, pulse));
        const std::string title = std::format("HYPER-FORGE  {}  ({:.1f}s){}",
                                              import_job_->filename, secs,
                                              import_queue_.empty() ? "" : std::format("  [+{} queued]", import_queue_.size()));
        ui.text(cx + 34.0f * sc, cy + 12.0f * sc, title, 13.8f * sc, th.text);

        const f32 cb_w = 58.0f * sc, cb_h = 22.0f * sc;
        const f32 cb_x = cx + card_w - cb_w - 12.0f * sc, cb_y = cy + 9.0f * sc;
        const bool cb_hov = (mx >= cb_x && mx <= cb_x + cb_w && my >= cb_y && my <= cb_y + cb_h);
        if (mx >= 0.0f) {
            ui.rect_rounded(cb_x, cb_y, cb_w, cb_h, 5.0f * sc,
                            cb_hov ? th.danger : th.card, renderer::ui_alpha(th.danger, cb_hov ? 0.0f : 0.60f), 1.0f * sc);
            ui.text(cb_x + 7.0f * sc, cb_y + 4.0f * sc, "CANCEL", 11.0f * sc, cb_hov ? th.on_accent : th.danger);
            if (cb_hov && lmb_press) {
                cancel_current_task();
            }
        }

        const std::string pct = std::format("{:3.0f}%", prog * 100.0f);
        const f32 pct_w = ui.measure_text(pct, 14.2f * sc);
        ui.text(cb_x - pct_w - 10.0f * sc, cy + 11.0f * sc, pct, 14.2f * sc, th.text);

        // Stage subtitle
        ui.text(cx + 18.0f * sc, cy + 33.0f * sc, stage, 12.0f * sc, is_live ? col_live : th.muted_text);

        // Live Cooperative Telemetry Strip: MMAP Zero-Copy | CPU Cores | GPU Ring 64MB | DMA Speed | Live Tex
        const f64 file_mb = static_cast<f64>(hf.file_bytes) / (1024.0 * 1024.0);
        const usize ring_mb = import_job_->dma_now.ring_capacity_bytes / (1024u * 1024u);
        const usize dma_b = import_job_->dma_now.total_dma_bytes >= import_job_->dma_start.total_dma_bytes
                                ? (import_job_->dma_now.total_dma_bytes - import_job_->dma_start.total_dma_bytes) : 0u;
        const f64 dma_ms = std::max(import_job_->dma_now.total_dma_ms - import_job_->dma_start.total_dma_ms, 0.001);
        const f64 gbps = dma_b > 0 ? ((static_cast<f64>(dma_b) / (1024.0 * 1024.0 * 1024.0)) / (dma_ms * 0.001)) : 0.0;
        const std::string telem = std::format("{} {:.1f}MB  |  CPU {}T  |  RING {}MB  |  DMA {:.1f}GB/s  |  TEX {}/{}",
                                              hf.zero_copy_mmap ? "MMAP-0COPY" : "IO", file_mb, hf.cpu_workers,
                                              ring_mb > 0 ? ring_mb : 64u, gbps,
                                              import_job_->streamed_tex_uploaded, hf.total_textures);
        ui.text(cx + 18.0f * sc, cy + 53.0f * sc, telem, 11.0f * sc, renderer::ui_alpha(th.accent, 0.92f));

        // Progress bar track + glowing fill
        const f32 bar_x = cx + 18.0f * sc;
        const f32 bar_y = cy + 76.0f * sc;
        const f32 bar_w = card_w - 36.0f * sc;
        const f32 bar_h = 12.0f * sc;
        ui.rect_rounded(bar_x, bar_y, bar_w, bar_h, bar_h * 0.5f, th.well, th.border, 1.0f * sc);
        const f32 fill_w = std::max(bar_h, bar_w * prog);
        if (prog > 0.005f) {
            ui.rect_rounded(bar_x, bar_y, std::min(fill_w, bar_w), bar_h, bar_h * 0.5f, dot_col);
            ui.rect(bar_x + bar_h * 0.5f, bar_y + 1.0f * sc, std::max(0.0f, std::min(fill_w, bar_w) - bar_h), 1.0f * sc,
                    Vec4{1.0f, 1.0f, 1.0f, 0.25f});
        }
    }

    struct BatchImportGrid {
        bool active = false;
        Vec3 origin{0.0f, 0.0f, 0.0f};
        u32 total_items = 0;
        u32 placed_count = 0;
        u32 cols = 2;
        u32 col = 0;
        f32 cursor_x = 0.0f;
        f32 row_z = 0.0f;
        f32 row_depth_z = 0.0f;
    };
    BatchImportGrid batch_import_grid_{};
    std::unique_ptr<AsyncImportJob> import_job_;
    std::vector<QueuedImport> import_queue_;
    std::vector<TaskRecord> task_history_;
    std::vector<RecentFile> recent_files_;
    std::array<f32, 3> left_scroll_{0.0f, 0.0f, 0.0f};
    bool solo_active_ = false;
    std::string solo_target_name_;
    std::vector<bool> solo_backup_;

    village::VillageMaterials mats_{};
    std::array<renderer::MeshId, 6> village_meshes_{};
    renderer::MeshId m_wall_blk_{};
    renderer::MeshId m_crate_{};
    renderer::MeshId m_phys_sphere_{};
    renderer::MaterialId mat_steel_ball_{};
    renderer::MaterialId mat_rubber_ball_{};
    renderer::MaterialId mat_wood_crate_{};
    renderer::MeshId m_pillar_{};
    renderer::MeshId m_boulder_{};
    renderer::MeshId m_slab_{};
    renderer::MeshId m_moss_{};
    renderer::MeshId m_plaster_{};
    renderer::MeshId m_puddle_{};
    renderer::MeshId m_plane_{};
    renderer::MeshId m_light_{};
    renderer::MeshId m_rect_panel_{};
    renderer::MeshId m_cine_cam_{};
    renderer::MeshId m_player_pawn_{};
    renderer::MeshId m_limestone_tile_{};
    renderer::MeshId m_limestone_floor_{};
    renderer::MeshId m_test_sphere_{};
    // 4K Shader & Lighting Benchmark cached assets (baked once on demand across all CPU cores)
    bool bm_ready_ = false;
    bool bm_scene_active_ = false;
    f32 last_pick_mx_ = -1e5f, last_pick_my_ = -1e5f;
    renderer::MeshId bm_sphere_{}, bm_cube_{}, bm_water_{}, bm_bottle_{}, bm_cup_{};
    renderer::MaterialId bm_floor_mat_{}, bm_iron_mat_{}, bm_gold_mat_{}, bm_copper_mat_{}, bm_wall_mat_{};
    renderer::MaterialId bm_chrome_mat_{}, bm_red_lacquer_mat_{}, bm_blue_polymer_mat_{}, bm_matte_clay_mat_{};
    renderer::MaterialId bm_dark_plinth_mat_{}, bm_pool_basin_mat_{}, bm_cornell_red_mat_{}, bm_cornell_blue_mat_{};
    renderer::MaterialId bm_neon_amber_mat_{}, bm_neon_cyan_mat_{}, bm_beam_mat_{}, bm_glow_orb_mat_{};
    physics::LiquidSimulation liquid_sim_{};
    physics::LiquidConfig liquid_cfg_{};
    u32 strike_cell_count_ = 16u;
    f32 strike_impulse_ = 13.0f;
    struct StrikeSectionDef {
        Vec3 center_offset{0, 0, 0};
        Vec3 size{1, 1, 1};
        u8 material_id = 1;
        int building_id = 0;
        bool shattered = false;
        renderer::MaterialId pbr_mat{};
    };
    renderer::MeshId m_highway_ground_{}, m_fireball_{}, m_smoke_puff_{}, m_missile_{}, m_crater_{};
    guerrilla_strike::StrikeVfxSystem strike_vfx_{};
    physics::ExplosionSystem explosion_sys_{};
    physics::ExplosionPreset explosion_preset_ = physics::ExplosionPreset::GroundImpact;
    struct DelayedAudioCue { Vec3 pos{0, 0, 0}; f32 remaining = 0.0f; f32 power = 1.0f; };
    std::vector<DelayedAudioCue> delayed_booms_;
    bool strike_air_raid_active_ = false;
    int strike_target_bld_ = 0;
    f32 strike_trail_accum_ = 0.0f;
    std::vector<StrikeSectionDef> strike_section_defs_;
    std::vector<std::pair<u32, u32>> strike_shard_map_;
    std::vector<int> strike_sections_;
    std::vector<int> strike_smokes_;
    std::vector<Vec3> strike_smoke_vel_;
    int destructible_entity_ = -1;
    int strike_missile_ent_ = -1, strike_flash_ent_ = -1, strike_fireball_ent_ = -1, strike_crater_ent_ = -1;
    std::vector<int> destructible_shards_;
    bool destructible_shattered_ = false;
    bool strike_missile_active_ = false;
    bool strike_pending_detonate_ = false;
    bool strike_from_raid_ = false;                  // pending detonation came from an air-raid bomb (its fire/boom already played)
    std::vector<std::pair<int, Vec3>> strike_queue_; // further air-raid targets waiting for the single pending-detonation slot
    int explosion_flash_ent_ = -1;                    // cached index of the "ExplosionFlashLight" entity (validated by name)
    bool strike_slowmo_ = true;
    bool strike_shake_ = true;
    int strike_scene_mode_ = 0; // 0 = 4-Story District Tower, 1 = Rock Pillar
    f32 strike_rocket_speed_ = 0.95f;
    f32 strike_power_ = 1.15f;
    f32 strike_missile_t_ = 0.0f;
    f32 strike_fx_age_ = -1.0f;
    f32 strike_slowmo_timer_ = 0.0f;
    f32 strike_shake_trauma_ = 0.0f;
    Vec3 strike_origin_{0, 0, 0};
    Vec3 strike_target_{0, 0, 0};
    Vec3 strike_missile_start_{0, 0, 0};
    f32 destructible_ground_y_ = 0.0f;
    renderer::MeshId m_bottle_{}, m_cup_{}, m_cup_liquid_{}, m_pour_stream_{}, m_ice_{}, m_cork_{};
    int bottle_entity_ = -1, cork_entity_ = -1, cup_entity_ = -1, cup_liquid_entity_ = -1, pour_stream_entity_ = -1;
    std::array<int, 3> ice_entity_{{-1, -1, -1}};
    math::Vec3 bottle_prev_pos_{0, 0, 0};
    math::Vec3 bottle_prev_vel_{0, 0, 0};
    math::Vec3 bottle_base_pos_{0, 0, 0};
    bool bottle_have_prev_ = false;
    f32 cup_fill_ = 0.28f;
    f32 ui_pour_tilt_ = 0.0f;
    f32 pour_tilt_cur_ = 0.0f;
    f32 pour_anim_t_ = 0.0f;
    // Live media controls (mirrored into WorldSettings each frame)
    f32 ui_glass_ior_ = 1.52f, ui_glass_abs_ = 0.22f, ui_glass_rough_ = 0.004f, ui_glass_disp_ = 0.014f;
    f32 ui_liquid_ior_ = 1.333f, ui_liquid_abs_ = 1.0f, ui_bubbles_ = 0.35f, ui_ice_frost_ = 0.25f;
    f32 ui_wave_amp_ = 1.0f, ui_damping_ = 0.055f;
    math::Vec3 ui_tint_{0.82f, 0.38f, 0.08f};
    renderer::MaterialId limestone_paver_mat_{};
    f32 limestone_seed_ = 1.0f;
    u32 limestone_res_ = 0u;
    std::array<renderer::MaterialId, 6> emissive_mats_{};
    bool megalights_showcase_ = false;
    SkyConfig pre_megalights_sky_{};
    std::vector<renderer::SceneLight> mega_lights_;
    std::vector<renderer::WorldDrawItem> mega_fixtures_;
    renderer::MeshId clay_opaque_{};
    renderer::MeshId clay_two_sided_{};
    renderer::MeshId clay_water_{};
    std::vector<renderer::MeshId> clay_part_meshes_;
    std::vector<clay::ClayPart> clay_parts_meta_;
    std::vector<village::Collider> clay_colliders_;
    std::vector<std::pair<std::string, renderer::MaterialId>> mat_palette_;
    std::unordered_map<std::string, renderer::MaterialId> material_asset_cache_;
    std::unordered_map<std::string, rhi::TextureHandle> texture_asset_cache_;
    std::vector<AssetPrefab> prefabs_;
    // ---- NOVA CHRONO-SCRUBBER: 128-Step Named Timeline + Temporal Glide Spring Engine ----
    static constexpr usize kChronoMaxNodes = 128;
    nova::editor::CommandStack commands_{32};
    std::vector<ChronoNode> chrono_nodes_;
    usize chrono_cursor_ = 0;
    ChronoCapture pending_before_{};
    std::string pending_undo_label_{"Edit"};
    bool undo_pending_ = false;
    u64 undo_push_serial_ = 0; // bumped by every push_undo; lets edit probes detect an already-recorded step
    u64 last_coalesce_tag_ = 0;
    f64 last_coalesce_time_ = -10.0;
    std::unordered_map<u64, ChronoGlide> chrono_glide_;
    f32 chrono_hud_timer_ = 0.0f;
    bool chrono_hud_pinned_ = false;
    bool chrono_scrubbing_ = false;
    std::vector<CraftEntity> play_snapshot_;
    // Rest of the editor state Stop restores (see enter_play_mode / stop_play_mode).
    SkyConfig play_sky_snapshot_{};
    int play_selected_snapshot_ = -1;
    std::unordered_set<int> play_multi_selected_snapshot_{};
    int play_bound_actor_snapshot_ = -1;

    [[nodiscard]] std::vector<u64> entity_guid_list() const {
        std::vector<u64> g;
        g.reserve(entities.size());
        for (const auto& e : entities) g.push_back(e.guid);
        return g;
    }

    // Call after `entities` changed shape (erase / insert / reorder). Index references follow their entity by
    // guid; a reference to a removed entity becomes -1 instead of silently pointing at its neighbour.
    void remap_entity_refs(const std::vector<u64>& guids_before) {
        const nova::editor::GuidIndex now(entity_guid_list());
        selected = nova::editor::remap_index(selected, guids_before, now);
        std::unordered_set<int> multi;
        for (int i : multi_selected_) {
            if (const int j = nova::editor::remap_index(i, guids_before, now); j >= 0) multi.insert(j);
        }
        multi_selected_ = std::move(multi);
        actor_studio_.bound_entity_idx = nova::editor::remap_index(actor_studio_.bound_entity_idx, guids_before, now);
    }
    bool pointer_over_ui_ = false;
    bool ui_press_capture_ = false;
    int dragging_prefab_ = -1;
    u32 active_slider_id_ = 0;
    f64 last_poly_sync_ = 0.0;
    bool poly_sync_deferred_ = false;
    int active_gizmo_axis_ = -1;
    // Global transform axis lock (bit0=X, bit1=Y, bit2=Z). 0 = free. One bit = single axis, two bits = a plane (XY / XZ / YZ).
    u8 axis_lock_mask_ = 0;
    // Z-up display convention (like Blender / Unreal): the UI names the vertical axis Z and the depth axis Y.
    // Internally the engine stays Y-up, so scenes, files and math are untouched. UI X / Y / Z -> internal x / z / y.
    static constexpr int kUiAxis[3] = {0, 2, 1};
    // Compact toolbar: only Play | transform tools + snapping | view. Retopo, axis-lock chips, Wind and SGB live in
    // Tools menu / Inspector / hotkeys instead (they were crowding the main bar).
    static constexpr bool kCompactToolbar = true;
    void toggle_sgb_tool() {
        sgb_active_ = !sgb_active_;
        if (sgb_active_) {
            mesh_edit.active = false;
            if (sgb_bp_.nodes.empty()) {
                sgb_mode_ = SgbSubMode::DrawFootprint;
                toast("Smart Building ON - click the ground to draw a footprint");
            } else {
                toast("Smart Building ON");
            }
        } else {
            toast("Smart Building OFF");
        }
    }
    // Bits of axis_lock_mask_ are INTERNAL axes (bit0 x, bit1 y = vertical, bit2 z = depth); labels are UI names.
    [[nodiscard]] static const char* axis_mask_label(u8 mask) noexcept {
        switch (mask & 7) {
            case 1: return "X"; case 2: return "Z"; case 4: return "Y";
            case 3: return "XZ"; case 5: return "XY"; case 6: return "YZ"; default: return "XYZ";
        }
    }
    [[nodiscard]] const char* axis_lock_label() const noexcept {
        return (axis_lock_mask_ & 7) ? axis_mask_label(axis_lock_mask_) : "";
    }
    void sync_group_transform(const CraftEntity& src) noexcept {
        if (src.group_id == 0) return;
        for (auto& e : entities) {
            if (e.group_id == src.group_id) {
                e.position = src.position;
                e.rotation_deg = src.rotation_deg;
                e.rotation_quat = src.rotation_quat;
                e.use_quat_rotation = src.use_quat_rotation;
                e.quat_src_deg = src.quat_src_deg;
                e.scale = src.scale;
            }
        }
    }

    u32 next_group_id_ = 1;
    Vec2 gizmo_start_mouse_{0, 0};
    Vec3 gizmo_start_pos_{0, 0, 0};
    Vec3 gizmo_start_center_{0, 0, 0};
    Vec3 gizmo_start_rot_{0, 0, 0};
    math::Quat gizmo_start_quat_{0, 0, 0, 1};
    // ---- Water interaction emitters (ripples + foam from bodies hitting / floating in water)
    struct WaterFxImpact { Vec2 c{0, 0}; f32 age = 0.0f; f32 strength = 0.0f; f32 radius = 0.3f; };
    std::vector<WaterFxImpact> water_fx_impacts_;
    std::unordered_map<u64, u8> water_fx_was_in_;
    std::array<math::Vec4, 32> water_fx_packed_{};

    void update_water_fx(f32 dt) {
        water_fx_packed_.fill(math::Vec4{0.0f, 0.0f, 0.0f, 0.0f});
        for (auto& im : water_fx_impacts_) im.age += dt;
        std::erase_if(water_fx_impacts_, [](const WaterFxImpact& im) { return im.age > 3.5f; });

        struct Rect { f32 min_x, max_x, min_z, max_z, y; };
        std::vector<Rect> rects;
        for (const auto& we : entities) {
            if (!we.visible || we.kind != EntityKind::Water) continue;
            const f32 hx = std::max(1.0f, we.half_extents.x * std::abs(we.scale.x));
            const f32 hz = std::max(1.0f, we.half_extents.z * std::abs(we.scale.z));
            const Vec3 wc = we.world_center();
            rects.push_back({wc.x - hx, wc.x + hx, wc.z - hz, wc.z + hz, we.position.y});
        }
        struct Wake { Vec2 c; f32 s; f32 r; Vec2 v; };
        std::vector<Wake> wakes;
        const bool sim_running = !editor_mode || physics_sim_in_editor_;
        if (!rects.empty() && sim_running) {
            for (const auto& e : entities) {
                if (!e.visible || e.phys.body_id == physics::kInvalidBody ||
                    e.phys.body_type != physics::BodyType::Dynamic) continue;
                const auto* b = rigid_world_.get_body(e.phys.body_id);
                if (!b) continue;
                const Vec3 c = e.world_center();
                const Vec3 hs = e.world_size() * 0.5f;
                const Rect* rr = nullptr;
                for (const auto& r : rects) {
                    if (c.x >= r.min_x && c.x <= r.max_x && c.z >= r.min_z && c.z <= r.max_z) { rr = &r; break; }
                }
                const u64 key = static_cast<u64>(e.phys.body_id);
                const bool was_in = water_fx_was_in_[key] != 0u;
                const bool in = rr && (c.y - hs.y) < rr->y && (c.y + hs.y) > rr->y - 0.02f;
                water_fx_was_in_[key] = in ? 1u : 0u;
                if (!in) continue;
                const Vec3 v = b->linear_velocity;
                const f32 radius = std::clamp(std::max(hs.x, hs.z) * 0.9f, 0.05f, 6.0f);
                if (!was_in && v.y < -0.8f) {
                    // Entry splash: stronger for faster / heavier bodies (momentum ~ m v, cube-root of mass for size)
                    const f32 st = std::clamp(-v.y * 0.15f * std::cbrt(std::max(b->mass, 0.1f)), 0.25f, 1.6f);
                    water_fx_impacts_.push_back({{c.x, c.z}, 0.0f, st, radius});
                }
                const f32 vh = std::sqrt(v.x * v.x + v.z * v.z);
                wakes.push_back({{c.x, c.z}, std::clamp(0.15f + 0.35f * vh + 0.6f * std::abs(v.y), 0.0f, 1.2f), radius, {v.x, v.z}});
            }
        }
        // Pack: newest impacts first, then the strongest wakes (16 slots)
        std::sort(water_fx_impacts_.begin(), water_fx_impacts_.end(),
                  [](const WaterFxImpact& a, const WaterFxImpact& b) { return a.age < b.age; });
        std::sort(wakes.begin(), wakes.end(), [](const Wake& a, const Wake& b) { return a.s > b.s; });
        usize slot = 0;
        for (const auto& im : water_fx_impacts_) {
            if (slot >= 16u) break;
            water_fx_packed_[slot * 2] = {im.c.x, im.c.y, im.age, im.strength};
            water_fx_packed_[slot * 2 + 1] = {im.radius, 0.0f, 0.0f, 0.0f};
            ++slot;
        }
        for (const auto& w : wakes) {
            if (slot >= 16u) break;
            water_fx_packed_[slot * 2] = {w.c.x, w.c.y, 0.0f, std::max(w.s, 0.01f)};
            water_fx_packed_[slot * 2 + 1] = {w.r, 1.0f, w.v.x, w.v.y};
            ++slot;
        }
    }
    // Edit-mode wireframe edge cache (rebuilt only when the selected PolyMesh topology changes)
    std::vector<renderer::PolyEdge> edit_edges_cache_;
    u64 edit_edges_fp_ = 0;
    u64 edit_edges_owner_ = ~0ull;
    Vec2 gizmo_rot_tangent_{1.0f, 0.0f};   // screen-space tangent of the grabbed ring point (+ = positive rotation)
    f32 gizmo_rot_px_per_rad_ = 60.0f;     // screen pixels per radian along that tangent
    f32 gizmo_live_value_ = 0.0f;          // value shown in the drag readout (m / deg / scale)
    // Toolbar snap value menus (0 = Move grid, 1 = Rotate angle, 2 = Scale step)
    int open_snap_menu_ = -1;
    f32 snap_menu_x_ = 0.0f, snap_menu_y_ = 0.0f;
    bool snap_menu_hit_ = false;
    // Inspector top tabs: remember the last world/project page shown under "Properties"
    InspectorTab last_props_tab_ = InspectorTab::Render;

    // ---- Transform snapping helpers (Move grid snaps the absolute coordinate, like UE)
    [[nodiscard]] f32 snap_move_coord(f32 v) const noexcept {
        if (!snap_enabled) return v;
        const f32 s = std::max(snap_step, 0.001f);
        return std::round(v / s) * s;
    }
    [[nodiscard]] f32 snap_rotation_deg(f32 deg, bool force) const noexcept {
        if (!(rot_snap_enabled || force)) return deg;
        const f32 s = std::max(rot_snap_deg, 0.1f);
        return std::round(deg / s) * s;
    }
    [[nodiscard]] f32 snap_scale_value(f32 start, f32 v) const noexcept {
        if (!scale_snap_enabled) return v;
        const f32 s = std::max(scale_snap_step, 0.001f);
        return std::max(0.01f, start + std::round((v - start) / s) * s);
    }
    // Rotate about a WORLD axis (0=X,1=Y,2=Z) from a frozen start orientation. Pure yaw on an Euler-driven
    // entity stays a clean +deg on rotation_deg.y (Y is the outermost Euler rotation, so this is exact).
    static void rotate_entity_world(CraftEntity& e, const Vec3& start_deg, const math::Quat& start_q, bool start_was_quat,
                                    int axis, f32 deg) {
        if (axis == 1 && !start_was_quat) {
            e.rotation_deg = start_deg;
            e.rotation_deg.y = start_deg.y + deg;
            return;
        }
        const Vec3 ax = (axis == 0) ? Vec3{1, 0, 0} : (axis == 1 ? Vec3{0, 1, 0} : Vec3{0, 0, 1});
        e.set_orientation(math::axis_angle(ax, math::radians(deg)) * start_q);
    }
    Vec3 gizmo_start_scale_{1, 1, 1};
    f32 gizmo_start_light_radius_ = 0.25f;
    f32 gizmo_start_light_height_ = 0.50f;
    // Dynamic Object-Mode Modal Transform (R+X/Y/Z, W+X/Y/Z, E+X/Y/Z, Shift+X/Y/Z plane lock!)
    bool modal_transform_active_ = false;
    bool modal_transform_req_start_ = false;
    bool modal_transform_reset_needed_ = false;
    u8   modal_transform_axis_mask_ = 0; // 0 = uniform/free XYZ, 1=X, 2=UI Z (int y), 4=UI Y (int z), 3/5/6=planes
    u8   modal_transform_req_mask_ = 0;
    int  modal_transform_ent_ = -1;
    f32 gizmo_start_axis_t_ = 0.0f;
    bool gizmo_use_ray_axis_ = true;
    Vec2 gizmo_start_axis_dir_{1.0f, 0.0f};
    f32 gizmo_start_world_per_px_ = 0.01f;
    // Ortho CAD View (TOP / FRONT / RIGHT) direct 2D Gizmo (Move/Rotate/Scale) & click-through cycling state
    int ortho_drag_pane_ = -1;
    int ortho_drag_mode_ = 0; // 0=2D Plane, 1=U-axis, 2=V-axis, 3=Rotate, 4=ScaleU, 5=ScaleV, 6=ScaleUniform
    bool ortho_drag_undo_pushed_ = false;
    Vec2 ortho_drag_start_mouse_{0.0f, 0.0f};
    Vec3 ortho_drag_start_pos_{0.0f, 0.0f, 0.0f};
    Vec3 ortho_drag_start_rot_{0.0f, 0.0f, 0.0f};
    Vec3 ortho_drag_start_scale_{1.0f, 1.0f, 1.0f};
    f32 ortho_drag_start_angle_ = 0.0f;
    f32 ortho_rot_prev_angle_ = 0.0f;
    f32 ortho_rot_accum_ = 0.0f;
    math::Quat ortho_drag_start_quat_{0, 0, 0, 1};
    bool ortho_drag_start_was_quat_ = false;
    bool gizmo_start_was_quat_ = false;
    std::unordered_map<int, Vec3> ortho_drag_multi_starts_;
    f32 ortho_last_pick_mx_ = -1e5f;
    f32 ortho_last_pick_my_ = -1e5f;
    bool show_play_menu_ = false;
    f32 play_menu_x_ = 0.0f;

    // Advanced Surface Contact Lock visual feedback state
    struct SurfaceContactVisual {
        bool active = false;
        int axis = 0;          // 0=X, 1=Y, 2=Z
        Vec3 center{0, 0, 0};  // center of flush contact patch
        Vec3 half_size{0.5f, 0.5f, 0.5f};
        f32 timer = 0.0f;
        std::string target_name;
    };
    SurfaceContactVisual surface_contact_{};

    // AAA Right-Click Context Menu state (3D Viewport, 2D Ortho Views & Scene Hierarchy!)
    bool show_ctx_menu_ = false;
    Vec2 ctx_menu_pos_{0.0f, 0.0f};
    Vec3 ctx_spawn_world_{0.0f, 0.0f, 0.0f};
    Vec2 rmb_press_pos_{0.0f, 0.0f};
    bool rmb_click_candidate_ = false;
    bool ctx_opened_this_frame_ = false;

    // Phase 4 & 5: Floating Windows, Live Wind Telemetry & Visual PBR Material Graph State
    u32 floating_z_counter_ = 10;
    renderer::SliderTypeEdit slider_type_edit_{};   // universal "type an exact number" state for every slider
    renderer::UiCtx::FloatingWindowState win_wind_env_{101u, false, false, 980.0f, 130.0f, 342.0f, 448.0f, 0.0f, 1u};
    renderer::UiCtx::FloatingWindowState win_view_forces_{102u, false, false, 372.0f, 520.0f, 224.0f, 252.0f, 0.0f, 2u};
    renderer::UiCtx::FloatingWindowState win_mat_graph_{103u, false, false, 376.0f, 108.0f, 772.0f, 456.0f, 0.0f, 3u};

    // ---- NOVA Chrome-Style Window Tabbing & Side-by-Side Split Docking ----
    // Tool IDs: 0 = WindEnv, 1 = ViewForces, 2 = AssetStudio (3D Model + Material Graph), 3 = RigStudio
    std::vector<int> chrome_tab_order_{2, 3, 0, 1};
    int active_dock_tab_ = -1;     // -1 = Viewport only, 0..14 = active docked Chrome tool tab
    bool dock_split_mode_ = true;  // true = Side-by-Side (3D Viewport Left + Tool Tab Right), false = Full Chrome Tab
    f32 dock_split_ratio_ = 0.54f; // Left Viewport share [0.28 .. 0.76]
    bool dock_tab_isolated_ = false; // true = Active Chrome Tab (e.g. Blueprint) fills full workspace with panels collapsed
    bool iso_saved_left_ = true;
    bool iso_saved_right_ = true;
    bool iso_saved_cb_ = true;
    bool iso_saved_split_ = true;
    // Studio layout persistence (13_ui_floating_windows.inl) + mouse ownership between overlapping windows.
    bool layout_restored_ = false;
    nova::editor::LayoutStore layout_store_{};
    std::string layout_last_saved_{};
    f64 layout_save_check_t_ = -10.0;
    int float_press_owner_ = -1; // window that received the current mouse press (-1 = none)
    // Phase 2b: Event Wiring through the world EventBus (Window > Actor Graph Wiring). Bus before runtime:
    // members are destroyed in reverse order and the runtime must go first (ADR 0014).
    bool actor_graph_wiring_ = true; // Phase 6: wiring runs on the Actor Graph event bus by default
    nova::world::EventBus world_bus_{};
    nova::world::ActorRuntime actor_runtime_{world_bus_};
    bool wiring_bridge_ready_ = false;
    std::unordered_map<u64, std::string> wiring_signature_{};
    Vec3 wiring_player_feet_{0.0f, 0.0f, 0.0f};
    renderer::WorldRenderer* wiring_world_ = nullptr;
    // Phase C.1: authored Actor Graphs in Play. Asset cache is per Play session (file path -> asset).
    std::unordered_map<std::string, gameplay::actor::ActorAsset> play_actor_assets_{};
    bool play_graphs_spawned_ = false;
    // Phase E.1: player <-> actors. Health seen at the last broadcast (-1 = not sampled yet this Play).
    f32 player_signal_hp_ = -1.0f;
    bool show_tab_plus_menu_ = false;
    bool tab_plus_opened_this_frame_ = false;
    Vec2 tab_plus_pos_{0.0f, 0.0f};
    bool show_tools_overflow_menu_ = false;
    bool tools_overflow_opened_this_frame_ = false;
    Vec2 tools_overflow_pos_{0.0f, 0.0f};
    int tools_overflow_first_idx_ = 0;
    const char* qtool_hover_tip_ = nullptr;
    Vec2 qtool_hover_pos_{0.0f, 0.0f};
    Vec4 qtool_hover_col_{0.25f, 0.82f, 0.96f, 1.0f};
    f32 qtool_scroll_x_ = 0.0f;
    f32 qtool_scroll_target_x_ = 0.0f;
    bool qtool_drag_scroll_ = false;
    f32 qtool_drag_start_mx_ = 0.0f;
    f32 qtool_drag_start_sx_ = 0.0f;
    int dragging_chrome_tab_ = -1;
    Vec2 dragging_chrome_tab_start_{0.0f, 0.0f};
    Vec4 chrome_tab_strip_rect_{0.0f, 0.0f, 0.0f, 0.0f};
    Vec4 docked_pane_rect_{0.0f, 0.0f, 0.0f, 0.0f};
    int magnetic_dock_win_id_ = -1; // floating window currently hovering Chrome tab bar for instant drop-dock!

    enum class MatNodeKind : u8 {
        TexAlbedo = 0, TexNormal, TexRoughness, TexMetallic, TexAO,
        ColorParam, ScalarParam, Noise, Fresnel, Multiply, Lerp, OneMinus
    };
    struct MatNode {
        u32 id = 0;
        MatNodeKind kind = MatNodeKind::ScalarParam;
        std::string title{};
        f32 x = 16.0f;  // canvas-local px (at sc = 1.0)
        f32 y = 16.0f;
        Vec3 color{0.78f, 0.72f, 0.64f};
        f32 val_a = 0.5f; // scalar / scale / exponent / blend factor
        f32 val_b = 1.0f; // contrast / secondary param
        int tex_slot = -1; // 0..4 for Texture nodes
        int in_a = -1;     // connected source node index (-1 = none)
        int in_b = -1;     // second input for Multiply / Lerp
    };
    struct MatGraphState {
        // Material Graph preview on the loaded 3D model (edited material swapped into its slot) vs the ball.
        bool graph_preview_model = true;
        // Fullscreen Asset / Material Studio window (Full button or F11-free toggle; Esc exits).
        bool fullscreen = false;
        bool fs_was_docked = false;
        Vec4 fs_restore{0.0f, 0.0f, 0.0f, 0.0f};
        std::string name{"PBR_Material"};
        std::filesystem::path file_path{};
        Vec3 albedo{0.78f, 0.72f, 0.64f};
        f32 metallic = 0.12f;
        f32 roughness = 0.36f;
        f32 normal_scale = 1.0f;
        f32 ao_strength = 0.85f;
        f32 pom_depth = 0.015f;
        f32 uv_tile = 1.0f;
        f32 transmission = 0.0f;
        f32 ior = 1.50f;
        f32 clearcoat = 0.0f;
        Vec3 emissive{0.0f, 0.0f, 0.0f};
        bool wire_albedo = true;
        bool wire_normal = true;
        bool wire_roughness = true;
        bool wire_metallic = false;
        bool wire_ao = false;
        bool live_sync = true;
        std::array<std::string, 5> tex_rel{}; // 0=Albedo, 1=Normal, 2=Roughness, 3=Metallic, 4=AO
        std::array<renderer::ImageData, 5> tex_img{};
        std::array<rhi::TextureHandle, 5> tex_thumb{};
        bool tex_thumb_dirty = true;
        // Drag & drop of image files onto the Material Studio (canvas rect + texture node under the mouse, last frame).
        Vec4 drop_canvas{0.0f, 0.0f, 0.0f, 0.0f};
        int drop_hover_slot = -1;
        std::chrono::steady_clock::time_point drop_seen{};

        // Real Interactive Shader Logic Node Graph!
        std::vector<MatNode> nodes{};
        std::array<int, 8> master_in{-1, -1, -1, -1, -1, -1, -1, -1}; // 0=BaseColor, 1=Normal, 2=Roughness, 3=Metallic, 4=AO, 5=Transmission, 6=IOR, 7=Emissive
        f32 master_x = 342.0f;
        f32 master_y = 48.0f;
        u32 next_node_id = 1u;
        int active_node = 0;
        int dragging_node = -1;   // -1 none, >=0 node idx, -2 master node
        Vec2 drag_node_off{0.0f, 0.0f};
        int wiring_from_node = -1; // >=0 while dragging a live Bezier wire from output socket!
        std::vector<int> sel_nodes;   // multi-selection (active_node is the last clicked one)
        bool box_active = false;      // marquee on empty canvas
        Vec2 box_start{0.0f, 0.0f};
        Vec2 drag_prev{0.0f, 0.0f};   // dragged node's previous position (canvas units) -> delta for the others

        f32 sphere_yaw = 0.55f;
        f32 sphere_pitch = 0.35f;
        bool dragging_sphere = false;
        Vec2 sphere_drag_prev{0.0f, 0.0f};
        // Zero-stall 4-frame GPU ring buffer for instant HD Preview Ball (eliminates dev.wait_idle() 5ms stall!)
        std::array<rhi::TextureHandle, 4> preview_ring{};
        u32 preview_ring_idx = 0u;
        rhi::TextureHandle preview_tex{};
        bool preview_dirty = true;
        f32 last_render_ms = 0.0f;

        // Pro HSV Color Wheel Picker + Direct Numeric Slider Keyboard Entry!
        bool show_color_wheel = false;
        f32 wheel_val = 1.0f; // HSV Value [0..1]
        bool dragging_wheel = false;
        bool dragging_wheel_v = false;
        rhi::TextureHandle color_wheel_tex{};
        u32 editing_slider_id = 0u;
        std::string editing_slider_buf{};

        // Dynamic Unified 3D Model & Material Studio (smooth tab switching + live asset preview!)
        int studio_tab = 1; // 0 = 3D Model Studio, 1 = PBR Material Graph [PRO]
        f32 open_anim = 1.0f; // 0 -> 1 smooth cubic ease-out
        std::filesystem::path model_path{};
        std::string model_rel{};
        std::string model_name{};
        u64 model_guid = 0u;
        u64 model_size_bytes = 0u;
        bool model_has_vgeo = false;
        std::filesystem::path linked_mat_path{};
        std::filesystem::path pending_spawn_model{};

        // Real 3D Mesh Turntable Preview (100% async non-blocking polite serialized loader — 0.00 ms UI/audio hitch!)
        struct AsyncPreviewSlot {
            std::atomic<u64> gen{0u};
            std::mutex load_serial_mtx; // prevents concurrent giant GLB decodes from choking RAM/CPU
            std::mutex mtx;
            nova::editor::PreviewMesh ready_mesh{};
            renderer::ModelData ready_model{};
            bool has_ready_model = false;
            u64 ready_gen = 0u;
            bool has_ready = false;
            bool loading = false;
        };
        std::shared_ptr<AsyncPreviewSlot> async_preview = std::make_shared<AsyncPreviewSlot>();
        nova::editor::PreviewMesh model_preview_mesh{};
        renderer::ModelData loaded_model{};
        bool has_loaded_model = false;
        int model_anim_idx = -1;
        bool model_anim_playing = false;
        f32 model_anim_time = 0.0f;
        f32 model_anim_speed = 1.0f;
        int model_selected_mat = 0;
        f32 model_zoom = 1.0f;
        f32 model_yaw = 0.62f;
        f32 model_pitch = 0.22f;
        bool model_wireframe = false;
        bool model_preview_dirty = true;
        bool model_was_dragging = false;
        std::chrono::steady_clock::time_point model_last_tick{};
        std::array<rhi::TextureHandle, 4> model_preview_ring{};
        u32 model_preview_ring_idx = 0u;
        rhi::TextureHandle model_preview_tex{};
        u32 model_preview_w = 0u;
        u32 model_preview_h = 0u;
        f32 model_mat_scroll = 0.0f;
        f32 model_anim_scroll = 0.0f;

        // Hardware Vulkan GPU LookDev Preview State (Native 1:1 / SSAA sharp, progressive <=3ms/frame streaming!)
        std::vector<renderer::MeshId> gpu_model_meshes{};
        std::vector<renderer::MaterialId> gpu_model_mats{};
        std::vector<std::vector<renderer::Vertex>> gpu_skin_scratch{};
        std::vector<rhi::TextureHandle> gpu_stream_srgb{};
        std::vector<rhi::TextureHandle> gpu_stream_lin{};
        std::vector<rhi::TextureHandle> gpu_stream_nrm{};
        std::vector<renderer::MaterialId> gpu_stream_mats{};
        std::vector<Mat4> gpu_stream_rest_worlds{};
        std::vector<Vec4> model_mat_swatches{};
        usize gpu_stream_mat_idx = 0u;
        usize gpu_stream_prim_idx = 0u;
        bool gpu_stream_is_animated = false;
        Mat4 gpu_model_norm_xf = Mat4::identity();
        bool gpu_model_uploaded = false;
        bool gpu_anim_dirty = true;
        renderer::MeshId gpu_ball_mesh{};
        renderer::MaterialId gpu_ball_mat{};
        rhi::TextureHandle gpu_ball_albedo{};
        rhi::TextureHandle gpu_ball_normal{};
        rhi::TextureHandle gpu_ball_mr{};
        rhi::TextureHandle gpu_ball_ao{};
        bool gpu_ball_tex_dirty = true;
        u64 synced_vp_guid = 0u;
        u32 synced_vp_mat_id = 0u;
        std::string synced_vp_mat_path{};
        f32 synced_vp_poly_mat_id = -1.0f;
        u64 active_target_guid = 0u;
    };
    std::unordered_map<u32, MatCpuMapsCacheEntry> mat_cpu_maps_cache_{};
    int inspector_vgeo_slice_ = -1; // -1 = All VGeo slices, >=0 = specific slice material in Material Inspector
    MatGraphState mat_graph_{};
    renderer::UiCtx::FloatingWindowState win_rig_studio_{104u, false, false, 200.0f, 80.0f, 960.0f, 570.0f, 0.0f, 4u};
    renderer::UiCtx::FloatingWindowState win_pawn_studio_{105u, false, false, 160.0f, 64.0f, 1020.0f, 600.0f, 0.0f, 5u};
    renderer::UiCtx::FloatingWindowState win_actor_studio_{110u, false, false, 180.0f, 72.0f, 820.0f, 520.0f, 0.0f, 10u};
    renderer::UiCtx::FloatingWindowState win_hdri_studio_{106u, false, false, 180.0f, 72.0f, 980.0f, 580.0f, 0.0f, 6u};
    renderer::UiCtx::FloatingWindowState win_fracture_studio_{107u, false, false, 210.0f, 84.0f, 440.0f, 590.0f, 0.0f, 7u};
    renderer::UiCtx::FloatingWindowState win_grid_box_studio_{108u, false, false, 140.0f, 64.0f, 1020.0f, 635.0f, 0.0f, 8u};
    renderer::UiCtx::FloatingWindowState win_retopo_{109u, false, false, 120.0f, 120.0f, 320.0f, 380.0f, 0.0f, 9u};
    renderer::UiCtx::FloatingWindowState win_navmesh_{111u, false, false, 150.0f, 110.0f, 340.0f, 340.0f, 0.0f, 11u};
    renderer::UiCtx::FloatingWindowState win_export_game_{112u, false, false, 200.0f, 90.0f, 460.0f, 540.0f, 0.0f, 12u};
    renderer::UiCtx::FloatingWindowState win_game_ui_studio_{113u, false, false, 150.0f, 76.0f, 760.0f, 470.0f, 0.0f, 13u};
    renderer::UiCtx::FloatingWindowState win_explosion_studio_{114u, false, false, 180.0f, 84.0f, 760.0f, 445.0f, 0.0f, 14u};
    renderer::UiCtx::FloatingWindowState win_level_wiring_{115u, false, false, 200.0f, 90.0f, 860.0f, 520.0f, 0.0f, 15u};
    renderer::UiCtx::FloatingWindowState win_profiler_debugger_{116u, false, false, 220.0f, 94.0f, 620.0f, 520.0f, 0.0f, 16u};
    renderer::UiCtx::FloatingWindowState win_particle_fx_studio_{117u, false, false, 240.0f, 96.0f, 560.0f, 560.0f, 0.0f, 17u};
    renderer::UiCtx::FloatingWindowState win_cutscene_sequencer_{118u, false, false, 180.0f, 104.0f, 780.0f, 460.0f, 0.0f, 18u};
    renderer::UiCtx::FloatingWindowState win_localization_studio_{119u, false, false, 200.0f, 96.0f, 640.0f, 500.0f, 0.0f, 19u};
    renderer::UiCtx::FloatingWindowState win_world_streaming_{120u, false, false, 210.0f, 92.0f, 540.0f, 560.0f, 0.0f, 20u};
    bool debug_paused_ = false;
    bool debug_step_one_frame_ = false;
    struct ExportGameUiState {
        guerrilla::GameExportConfig cfg{};
        std::string output_parent_dir{};
        guerrilla::GameExportResult last_result{};
        bool initialized = false;
    };
    ExportGameUiState export_ui_{};

    struct GridBoxStudioState {
        renderer::GridBoxConfig cfg{};
        renderer::MeshId preview_mesh{};
        std::array<renderer::MeshId, 6> preview_slot_meshes{};
        u32 preview_slot_count = 1u;
        renderer::MaterialId preview_mat{};
        rhi::TextureHandle tex_albedo{};
        rhi::TextureHandle tex_normal{};
        rhi::TextureHandle tex_height{};
        rhi::TextureHandle tex_roughness{};
        rhi::TextureHandle tex_ao{};
        rhi::TextureHandle tex_metallic{};
        rhi::TextureHandle tex_orm{};
        rhi::TextureHandle tex_emissive{};
        rhi::TextureHandle tex_tile_preview{};
        f32 yaw = 0.68f;
        f32 pitch = 0.42f;
        f32 zoom = 1.05f;
        bool auto_spin = false;
        bool wireframe = false;
        bool orbit_dragging = false;
        Vec2 orbit_last_mouse{0.0f, 0.0f};
        int inspected_map = -1; // -1 = 3D LookDev, 0..5 = zoomed 2D PBR map
        int active_slot = 0;
        bool dirty_mesh = true;
        bool dirty_maps = true;
        f64 last_bake_ms = 0.0;
    };
    GridBoxStudioState grid_box_studio_{};
    renderer::MeshId m_grid_box_prefab_{};
    renderer::MaterialId mat_grid_box_prefab_{};

    // WP5 Fracture Studio & WP3 Whitewater Splash Coupling state
    FractureDebugView fracture_debug_view_ = FractureDebugView::None;
    physics::FractureMaterialPreset fracture_ui_material_ = physics::FractureMaterialPreset::Concrete;
    bool fracture_bake_from_selected_ = false;
    bool fracture_preview_cells_ = true;
    Vec3 fracture_bake_half_ext_{2.0f, 1.4f, 0.22f};
    f32 fracture_bake_seed_ = 1.0f;
    std::string fracture_last_nfrac_path_;
    physics::WhitewaterSim whitewater_sim_{};

    struct StudioSoftbox {
        std::string name{"Key Softbox"};
        bool enabled = true;
        u8 shape = 0;         // 0 = Rect Softbox, 1 = Round Dish/Umbrella, 2 = Linear Strip/Tube
        f32 azimuth_deg = -42.0f;   // [-180..+180] around studio dome
        f32 elevation_deg = 38.0f;  // [-85..+85] vertical angle
        f32 width_deg = 42.0f;      // angular width (deg)
        f32 height_deg = 32.0f;     // angular height (deg)
        f32 feather = 0.45f;        // 0.02 = razor-sharp studio reflection, 1.0 = ultra-soft buttery wrap!
        f32 tilt_deg = 0.0f;        // roll rotation around light axis
        Vec3 color{1.00f, 0.92f, 0.84f};
        f32 intensity = 6.5f;       // linear radiance multiplier
    };
    struct HdriStudioState {
        bool initialized = false;
        bool active = false;        // true when driving WorldRenderer's live 360° HDRI environment
        bool dirty = true;
        int preset_idx = 0;         // 0=Pixar Pastel Clay, 1=Softbox Pro, 2=Automotive, 3=Cyber Neon, 4=Golden Loft, 5=White Cove
        // 3-Zone Studio Cyclorama Dome Colors (used when no external base_hdri is loaded, or blended via cyclorama_mix)
        Vec3 zenith_color{0.95f, 0.86f, 0.82f};
        Vec3 horizon_color{0.97f, 0.89f, 0.84f};
        Vec3 ground_color{0.92f, 0.80f, 0.74f};
        int active_cyclorama_zone = 0; // 0=Zenith, 1=Horizon, 2=Floor Bounce
        // Global Non-Destructive HDR Color, Intensity & Contrast Grading (works on BOTH Studio Dome AND Imported .hdr/.exr!)
        f32 exposure_gain = 1.00f;
        f32 hdr_contrast = 1.00f;   // 0.40..2.40 around 0.18 middle-grey pivot in linear HDR space
        f32 saturation = 1.00f;     // 0.00..2.00
        f32 warmth = 0.00f;         // -1.0 (cool 9000K) .. +1.0 (warm 2800K)
        Vec3 color_tint{1.0f, 1.0f, 1.0f};
        // Optional loaded external .hdr / .exr panorama (stored at 512x256 float RGB for instant live grading + additive softboxes!)
        bool has_external_base = false;
        std::string external_name{};
        u32 ext_w = 0, ext_h = 0;
        std::vector<f32> ext_rgb{};
        // Interactive Studio Softboxes (click & drag directly on the 360° map!)
        std::vector<StudioSoftbox> lights{};
        int selected_light = 0;
        int dragging_light = -1;
        int active_slider = -1;
        f32 scrub_start_mx = 0.0f;   // relative scrub anchor (mouse x / value at press)
        f32 scrub_start_val = 0.0f;
        // Couples NOVA's Hardware Ray-Traced Soft Sun Shadow to the brightest Studio Softbox for buttery Pixar contact shadows!
        bool sync_key_sun = true;
        Vec3 key_dir{0.45f, 0.65f, -0.55f};
        Vec3 key_color{1.0f, 0.93f, 0.86f};
        f32 key_sun_intensity = 2.15f;
        f32 key_softness_rad = 0.135f;
        // Live 2D Equirectangular UI Preview Texture Ring (zero wait_idle!)
        renderer::HdriImage working_hdri{};
        std::array<rhi::TextureHandle, 4> map_tex_ring{};
        u32 map_ring_idx = 0u;
        rhi::TextureHandle map_tex{};
    };
    HdriStudioState hdri_studio_{};
    struct PawnStudioUiState {
        int active_tab = 0;       // 0=Blueprint Graph, 1=Character & Anim, 2=TPS/FPS & Move, 3=Audio & Sockets, 4=Anim Graph, 5=Controls, 6=Smart Retarget
        f32 retarget_left_scroll = 0.0f;
        f32 retarget_bone_scroll = 0.0f;
        int palette_cat = 0;
        u32 selected_node = 0;
        u32 dragging_node = 0;
        Vec2 drag_offset{0.0f, 0.0f};
        u32 wiring_from_node = 0;
        i32 wiring_from_pin = 0;
        Vec2 pan{0.0f, 0.0f};
        Vec2 pan_anchor{0.0f, 0.0f};
        bool panning = false;
        f32 zoom = 1.0f;
        int active_slider = -1;
        int preview_slot = -1;
        int selected_notify = -1;
        int anim_right_subtab = 0; // 0=Locomotion, 1=Air & Stance, 2=Combat & Action, 3=Anim Notifies
        bool show_ik_advanced = false;
        bool show_empty_slots = false;
        f32 anim_left_scroll = 0.0f;
        bool show_palette = true;
        bool show_telemetry = false; // starts collapsed for spacious AAA Blueprint canvas; 1-click toggle or opens on node select!
        // Quick-Add menu: drop a wire into empty canvas -> only the nodes that accept it
        bool quick_open = false;
        Vec2 quick_screen{0.0f, 0.0f};
        Vec2 quick_graph{0.0f, 0.0f};
        u32 quick_from_node = 0;
        i32 quick_from_pin = 0;
        std::string quick_filter{};
        f32 quick_scroll = 0.0f;
        int problem_cursor = -1;  // "N problems" pill cycles through problem nodes
        u32 last_selected_node = 0;
        // Hot reload of the last saved / loaded .nova.pawn.json
        std::filesystem::path bp_file{};
        std::filesystem::file_time_type bp_file_time{};
        f32 bp_last_poll = 0.0f;
        // Tab 4: Visual Animation State Machine Graph + Live 2D BlendSpace Pad
        Vec2 ag_pan{96.0f, 28.0f};
        Vec2 ag_pan_anchor{0.0f, 0.0f};
        bool ag_panning = false;
        f32 ag_zoom = 0.86f;
        bool ag_show_all_links = false;  // Clean primary lanes by default (UE5-style uncluttered graph)
        bool ag_show_labels = false;     // UE5 circular rule icons by default; hover/select or toggle Labels for full text
        bool ag_minimap_drag = false;
        int ag_selected_state = 0;       // index into animator.states() (-1 = none)
        int ag_selected_trans = -1;      // index into animator.transitions() (-1 = none)
        int ag_dragging_state = -1;
        Vec2 ag_drag_offset{0.0f, 0.0f};
        int ag_wiring_from = -2;         // -2 = inactive, -1 = Any State, >=0 = state index
        bool ag_pad_live = true;         // Live 2D BlendSpace Pad drives character in viewport when Anim Graph tab is open
        bool ag_pad_dragging = false;
        Vec2 ag_pad_vec{0.0f, 0.0f};     // x = Strafe L/R [-1..1], y = Back/Fwd [-1..1]
        bool ag_pad_grounded = true;
        bool ag_pad_sprint = false;
        bool ag_pad_crouch = false;
        bool ag_pad_slide = false;
        bool ag_pad_aim = false;
        int ag_dragging_notify = -1;
        bool ag_scrubbing_playhead = false;
    };
    int workspace_mode_ = 0; // 0=Scene, 1=Blueprint, 2=Animation, 3=Debug
    PawnStudioUiState pawn_ui_{};
    f32 bp_canvas_hover_t_ = -1.0f; // last time the mouse was over the Blueprint canvas (keeps Del local to it)
    gameplay::PawnSystem pawn_sys_{};
    std::unique_ptr<physics::ActiveRagdoll> pawn_ragdoll_{};
    bool pawn_ragdoll_active_ = false;
    f32 pawn_ragdoll_muscle_ = 0.0f;
    f32 pawn_ragdoll_grab_dist_ = 3.2f;
    Vec3 pawn_ragdoll_feet_{0.0f, 0.0f, 0.0f};
    f32 pawn_ragdoll_yaw_ = 0.0f;
    std::vector<renderer::MeshId> pawn_gpu_meshes_{};
    std::vector<renderer::MaterialId> pawn_gpu_mats_{};
    std::vector<std::vector<renderer::Vertex>> pawn_skin_scratch_{};
    // Weapon of the armed pack, drawn on the "WeaponR" socket (armed) or "HolsterR" (holstered)
    struct PawnWeaponPart {
        renderer::MeshId mesh{};
        renderer::MaterialId material{};
        Mat4 local = Mat4::identity();
    };
    std::vector<PawnWeaponPart> pawn_weapon_parts_{};
    std::string pawn_weapon_uploaded_{};
    gameplay::WeaponMeshAnalysis pawn_weapon_analysis_{};
    std::unordered_map<std::string, std::shared_ptr<audio::AudioClip>> pawn_wav_cache_{};
    renderer::MeshId rig_cube_mesh_{};
    renderer::MeshId rig_cyl_mesh_{};
    renderer::MaterialId rig_mat_spine_{};
    renderer::MaterialId rig_mat_left_{};
    renderer::MaterialId rig_mat_right_{};
    struct RigStudioState {
        bool initialized = false;
        nova::rig::human::AutoRigHuman rig{};
        nova::rig::human::TestScenario scenario = nova::rig::human::TestScenario::BindPose;
        int wizard_step = 0; // 0 = Body Landmarks (AccuRIG), 1 = Fingers (0..5), 2 = Bind & QA Test
        int active_guide_pin = 0; // 0..11 in kAccuRigPins
        int hand_zoom = 0; // 0 = Full Body, 1 = Zoom Left Hand, 2 = Zoom Right Hand
        bool edit_landmarks = true;
        u32 selected_bone = static_cast<u32>(nova::rig::human::BoneId::Neck);
        f32 anim_time = 0.0f;
        f32 anim_speed = 1.0f;
        bool scene_dirty = true;
        // NOVA Mannequin Reference Guide Texture (assets/ui/nova_rig_reference.jpg)
        rhi::TextureHandle ref_tex{};
        bool ref_tex_tried = false;
        // Loaded User 3D Character Mesh for Live AccuRIG Placement & Skinned Deformation Preview!
        std::string model_name{};
        std::filesystem::path model_path{};
        std::vector<Vec3> mesh_verts{};        // Normalized bind-pose vertices (feet at Y=0, centered X/Z)
        std::vector<Vec3> mesh_normals{};      // Smooth studio vertex normals
        std::vector<Vec3> mesh_deformed{};     // Live LBS-skinned vertices during Step 3 QA!
        std::vector<Vec3> mesh_deformed_nrm{}; // Live LBS-rotated normals during Step 3 QA!
        std::vector<std::array<u32, 3>> mesh_tris{}; // Watertight connected triangles (Rossignac-Borrel clustered for high-poly)
        std::vector<Vec3> hand_src_verts{};          // Full-res local hand triangles for topological finger tracing
        std::vector<std::array<u32, 3>> hand_src_tris{};
        std::vector<nova::rig::human::SkinWeight4> mesh_weights{};
        bool mesh_bound = false;
#ifdef NOVA_WITH_SKINTOKENS
        std::filesystem::path skintokens_bundle_dir{};
        std::vector<nova::rig::human::SkinWeight4> learned_skin_weights{};
        std::future<std::pair<std::vector<nova::rig::human::SkinWeight4>, std::string>> learned_skin_job{};
        bool learned_skin_running = false;
        u64 learned_skin_mesh_revision = 0;
        u64 mesh_revision = 0;
        u64 learned_skin_rig_signature = 0;
        u64 learned_skin_job_rig_signature = 0;
#endif
        // Hardware raster viewport (GPU look-dev pass, no ray tracing): the character as a dynamic mesh,
        // CPU-skinned each frame in Step 3. The CPU z-buffer preview below stays as the fallback.
        bool gpu_view = true;
        renderer::MeshId gpu_mesh{};
        usize gpu_mesh_vcount = 0, gpu_mesh_tcount = 0;
        const void* gpu_mesh_src = nullptr;
        bool gpu_mesh_posed = false;
        std::vector<renderer::Vertex> gpu_verts{};
        // Zero-Stall 4-Frame GPU Ring Z-Buffer Studio Metallic Preview Texture (0.00ms when static!)
        std::array<rhi::TextureHandle, 4> preview_ring{};
        rhi::TextureHandle preview_tex{};
        u32 preview_ring_idx = 0u;
        bool preview_dirty = true;
        bool preview_is_hd = false;
        f32 last_cam_theta = -999.0f;
        f32 last_cam_phi = -999.0f;
        f32 last_cam_dist = -999.0f;
        Vec3 last_cam_focus{-999.0f, -999.0f, -999.0f};
        f32 last_aspect = -1.0f;
        int last_hand_zoom = -1;
        int last_wizard_step = -1;
        std::vector<u8> preview_rgba{};
        std::vector<f32> preview_zbuf{};
        std::vector<Vec3> preview_nbuf{};
        // Smooth Damped 3D Viewport Navigation (Orbit + Pan + Macro Zoom + Focus) & Joint/Finger/IK Drag
        f32 cam_theta = 0.0f; // Front view by default (exact AccuRIG front alignment!)
        f32 cam_phi = 1.54f;
        f32 cam_dist = 2.65f;
        Vec3 cam_focus{0.0f, 0.90f, 0.0f};
        f32 cam_target_theta = 0.0f;
        f32 cam_target_phi = 1.54f;
        f32 cam_target_dist = 2.65f;
        Vec3 cam_target_focus{0.0f, 0.90f, 0.0f};
        bool cam_focus_init = false;
        bool orbit_dragging = false;
        bool pan_dragging = false;
        int drag_joint = -1;
        int drag_ik = -1;
        int drag_finger_side = -1;   // 0=Left, 1=Right
        int drag_finger_idx = -1;    // 0..4 (Thumb..Pinky)
        int drag_finger_pt = -1;     // 0=Base, 1=J1, 2=J2, 3=Tip
        int hover_joint = -1;
        int hover_finger_side = -1;
        int hover_finger_idx = -1;
        int hover_finger_pt = -1;
        f32 drag_depth = 2.6f;
        f32 last_mx = 0.0f, last_my = 0.0f;
        // Live 3D Scene Skeleton entities (24 joints)
        bool scene_spawned = false;
        u64 target_entity_guid = 0u;     // Bound character entity in scene (3D rig aligns & tracks its pos/rot/scale!)
        f32 scene_yaw_offset_deg = 0.0f; // Quick +90°/+180° facing alignment trim for non-+Z GLB exports
        Vec3 scene_origin{0.0f, 0.0f, 0.0f};
        std::array<int, nova::rig::human::kBoneCount> scene_bone_entities = [] {
            std::array<int, nova::rig::human::kBoneCount> a{};
            a.fill(-1);
            return a;
        }();
    };
    RigStudioState rig_studio_{};
    Vec3 last_cam_pos_{0.0f, 2.0f, 5.0f};
    Vec3 last_cam_target_{0.0f, 1.0f, 0.0f};
    bool sec_wind_general_ = true;
    bool sec_wind_turbulence_ = true;
    bool sec_wind_coupling_ = true;
    std::string wind_help_title_{"WindVariationRateMultiplier"};
    std::string wind_help_desc_{"Multiplier for the wind variation rate. A higher value means faster fluctuations in the wind."};
    f32 wind_sim_time_ = 0.0f;
    f32 wind_live_speed_ = 18.0f;
    f32 wind_live_gust_ = 18.0f;
    std::array<f32, 96> wind_hist_speed_{};
    std::array<f32, 96> wind_hist_gust_{};
    u32 wind_hist_head_ = 0;
    f32 wind_hist_accum_ = 0.0f;
    bool wind_water_base_captured_ = false;
    f32 wind_water_base_height_ = 0.28f;
    f32 wind_water_base_chop_ = 0.82f;

    // ---- NOVA Studio 1.0 Async Asset VFS, LRU Thumbnail Cache & Content Browser State
    nova::editor::AssetVfs asset_vfs_{};
    nova::editor::ThumbnailCache thumb_cache_{128};
    nova::editor::EditorLogBuffer log_buf_{512};
    bool vfs_initialized_ = false;
    // FrostEd-style real Menu Bar & Viewport Dropdowns + Output Log + Modals
    int open_top_menu_ = -1; // 0=Project, 1=Edit, 2=Scene, 3=Assets, 4=Tools, 5=Window, 6=Help
    std::array<f32, 7> top_menu_x_{};
    bool top_menu_from_toolbar_ = false;
    f32 top_menu_toolbar_x_ = 0.0f;
    int open_vp_menu_ = -1;  // 0=View, 1=Filter, 2=Camera, 3=Capture, 4=Views
    std::array<f32, 5> vp_menu_x_{};
    f32 vp_menu_y_ = 0.0f;
    int log_filter_level_ = 0; // 0=All, 1=Info+, 2=Warn, 3=Error
    std::string log_search_{};
    f32 log_scroll_ = 0.0f;
    std::vector<nova::editor::LogEntry> log_view_cache_;
    bool show_shortcuts_modal_ = false;
    bool show_about_modal_ = false;
    bool over_status_bar_ = false;
    // Phase 2 FrostEd Property Grid Inspector state
    std::string insp_filter_{};
    // Inspector search: section title -> labels learned from widgets drawn inside it (see UiCtx::filter_learn).
    std::unordered_map<std::string, std::string> insp_learned_keywords_{};
    std::string num_edit_buf_{};
    u32 num_edit_id_ = 0;
    // Contextual Inspector: only Transform starts open; other components start collapsed and only appear when
    // the selected object actually has them (or the user adds them with "+ Add Component").
    bool sec_obj_transform_ = true;
    bool sec_obj_mesh_ = false;
    bool sec_obj_physics_ = false;
    bool sec_obj_script_ = false;
    bool sec_obj_uv_ = false;
    bool add_component_open_ = false;
    u64 comp_script_guid_ = 0;   // entity the user added an (empty) Script component to
    u64 comp_physics_guid_ = 0;  // non-mesh entity the user added Physics to
    bool sec_obj_pbr_ = true;
    bool sec_obj_special_ = true;
    u64 next_entity_guid_ = 0x7382E62A0001ull;

    // ---- NOVA-Script (AI-First Sandboxed Lua 5.4.7 + Instant Hot-Reload)
    nova::scripting::ScriptEngine script_engine_{};
    bool script_cb_bound_ = false;
    f32 script_time_sec_ = 0.0f;
    bool prev_script_editor_mode_ = true;
    const platform::Input* script_input_ptr_ = nullptr;
    renderer::WorldRenderer* script_world_ptr_ = nullptr;
    Vec3 script_cam_pos_{0.0f, 1.7f, 0.0f};
    Vec3 script_cam_fwd_{0.0f, 0.0f, -1.0f};
    std::vector<u64> pending_script_destroy_uids_;
    std::string pending_script_load_scene_{};

    static bool query_script_key(const platform::Input* inp, std::string_view raw, bool edge_press) noexcept {
        if (!inp || raw.empty()) return false;
        std::string k;
        k.reserve(raw.size());
        for (char c : raw) {
            if (c != ' ' && c != '_' && c != '-') {
                k.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
            }
        }
        auto chk_mb = [&](platform::MouseButton b) {
            return edge_press ? inp->was_pressed(b) : inp->is_down(b);
        };
        auto chk_k = [&](platform::Key key) {
            return edge_press ? inp->was_pressed(key) : inp->is_down(key);
        };
        if (k == "LMB" || k == "MOUSE0" || k == "MOUSELEFT") return chk_mb(platform::MouseButton::Left);
        if (k == "RMB" || k == "MOUSE1" || k == "MOUSERIGHT") return chk_mb(platform::MouseButton::Right);
        if (k == "MMB" || k == "MOUSE2" || k == "MOUSEMIDDLE") return chk_mb(platform::MouseButton::Middle);
        if (k.size() == 1u) {
            const char c = k[0];
            if (c >= 'A' && c <= 'Z') {
                return chk_k(static_cast<platform::Key>(static_cast<u16>(platform::Key::A) + (c - 'A')));
            }
            if (c >= '0' && c <= '9') {
                return chk_k(static_cast<platform::Key>(static_cast<u16>(platform::Key::Num0) + (c - '0')));
            }
        }
        if (k == "SPACE") return chk_k(platform::Key::Space);
        if (k == "SHIFT" || k == "LSHIFT" || k == "LEFTSHIFT") return chk_k(platform::Key::LeftShift) || chk_k(platform::Key::RightShift);
        if (k == "CTRL" || k == "LCTRL" || k == "LEFTCTRL") return chk_k(platform::Key::LeftCtrl) || chk_k(platform::Key::RightCtrl);
        if (k == "ALT" || k == "LALT" || k == "LEFTALT") return chk_k(platform::Key::LeftAlt) || chk_k(platform::Key::RightAlt);
        if (k == "TAB") return chk_k(platform::Key::Tab);
        if (k == "ENTER" || k == "RETURN") return chk_k(platform::Key::Enter);
        if (k == "ESC" || k == "ESCAPE") return chk_k(platform::Key::Escape);
        if (k == "BACKSPACE") return chk_k(platform::Key::Backspace);
        if (k == "DELETE" || k == "DEL") return chk_k(platform::Key::Delete);
        if (k == "UP") return chk_k(platform::Key::Up);
        if (k == "DOWN") return chk_k(platform::Key::Down);
        if (k == "LEFT") return chk_k(platform::Key::Left);
        if (k == "RIGHT") return chk_k(platform::Key::Right);
        if (k.size() >= 2u && k[0] == 'F') {
            const int fn = std::atoi(k.c_str() + 1);
            if (fn >= 1 && fn <= 12) {
                return chk_k(static_cast<platform::Key>(static_cast<u16>(platform::Key::F1) + (fn - 1)));
            }
        }
        // Gamepad buttons: "Pad A", "Pad RT", "Pad Start", "Pad Up"...
        if (k.starts_with("PAD")) {
            platform::PadButton pb{};
            if (platform::pad_button_from_name(k, pb)) return edge_press ? inp->was_pressed(pb) : inp->is_down(pb);
        }
        return false;
    }

    [[nodiscard]] int find_entity_for_script(u64 uid, std::string_view name_or_tag) const noexcept {
        if (uid != 0u) {
            for (usize i = 0; i < entities.size(); ++i) {
                if (entities[i].guid == uid) return static_cast<int>(i);
            }
        }
        if (!name_or_tag.empty()) {
            for (usize i = 0; i < entities.size(); ++i) {
                if (entities[i].name == name_or_tag) return static_cast<int>(i);
            }
            for (usize i = 0; i < entities.size(); ++i) {
                if (entities[i].tag == name_or_tag) return static_cast<int>(i);
            }
        }
        return -1;
    }

    std::filesystem::path resolve_script_path(const std::string& rel_or_abs) const {
        if (rel_or_abs.empty()) return {};
        std::filesystem::path p(rel_or_abs);
        if (p.is_absolute()) return p;
        return asset_vfs_.root() / p;
    }

    void open_external_file(const std::filesystem::path& abs_path) {
        if (abs_path.empty()) return;
#ifdef _WIN32
        const std::wstring w = abs_path.wstring();
        const std::string cmd = "cmd /c start \"\" \"" + abs_path.string() + "\"";
        (void)w;
        std::system(cmd.c_str());
#endif
    }

    void create_and_attach_script(CraftEntity& ent, nova::scripting::ScriptTemplate tpl) {
        ensure_vfs_initialized();
        const std::filesystem::path scripts_dir = asset_vfs_.root() / "Scripts";
        std::error_code ec;
        std::filesystem::create_directories(scripts_dir, ec);
        const char* base = nova::scripting::ScriptEngine::template_filename(tpl);
        std::filesystem::path dest = scripts_dir / base;
        if (!std::filesystem::exists(dest, ec)) {
            std::ofstream out(dest, std::ios::binary | std::ios::trunc);
            if (out.is_open()) {
                out << nova::scripting::ScriptEngine::template_source(tpl);
                out.flush();
            }
        }
        ent.script_path = (std::filesystem::path("Scripts") / base).generic_string();
        ent.script_enabled = true;
        ent.script_run_in_editor = true;
        const u64 uid = ensure_entity_guid(ent);
        script_engine_.remove_entity(uid);
        asset_vfs_.request_rescan();
        scene_dirty = true;
        toast("Attached Lua script: " + ent.script_path + " (Live Hot-Reload ON!)");
    }

    u64 ensure_entity_guid(CraftEntity& e) noexcept {
        if (e.guid == 0) e.guid = next_entity_guid_++;
        return e.guid;
    }

    // ---- Entity identity (entity unification plan, step 3.1) ----
    // Every entity keeps a unique, non-zero GUID; GUID lookups use entity_index_, rebuilt whenever the entity list
    // changes. The selection is remembered by GUID: when entities are added, deleted or reordered under it, it
    // follows its object instead of landing on whatever now sits at the old index. Called once per frame.
    std::unordered_map<u64, int> entity_index_;
    std::vector<u64> entity_guid_order_;
    int synced_selected_ = -1;
    u64 synced_selected_guid_ = 0u;
    std::vector<int> synced_multi_;
    std::vector<u64> synced_multi_guids_;

    [[nodiscard]] u64 entity_guid_at(int idx) const noexcept {
        return (idx >= 0 && idx < static_cast<int>(entities.size())) ? entities[static_cast<usize>(idx)].guid : 0u;
    }

    // Components that only hold defaults are dropped again (reading them still yields the defaults), so an entity
    // carries only the components of what it is. Step 3.3 of the entity unification plan.
    static void trim_entity_components(CraftEntity& e) {
        (void)e.light.trim();
        (void)e.terrain.trim();
        (void)e.camera.trim();
        (void)e.pawn.trim();
        (void)e.cloth.trim();
        (void)e.emitter.trim();
        (void)e.disintegrator.trim();
        (void)e.grid_box_cfg.trim();
        (void)e.smart.trim();
    }

    // Reading a component through a non-const entity creates it, and many per-frame loops do that. Trimming on
    // every frame would allocate and free those components again each frame, so the live scene is trimmed every
    // 64th frame (at the top of the frame, when no code holds a component reference). Snapshots (undo, Play,
    // simulation) trim their own copy right away, which never touches the live entities.
    u32 component_trim_tick_ = 0u;
    static void trim_components_of(std::vector<CraftEntity>& list) {
        for (auto& e : list) trim_entity_components(e);
    }

    // ---- Hierarchy (entity unification plan, step 3.4) ----
    // World transforms stay authoritative (position / rotation_deg / scale), so nothing else in the engine changes.
    // Once per frame, parents first:
    //  - a child moved this frame (gizmo, script, Inspector, undo) re-captures its transform relative to the parent;
    //  - otherwise it follows its parent: world = parent world * local.
    // In Play a Dynamic rigid body child is driven by physics alone (it only re-captures its local transform).
    // A missing parent (deleted) or a cycle makes the entity a root again, keeping its world transform.
    void update_entity_hierarchy() {
        const usize n = entities.size();
        bool any_parent = false;
        for (const auto& e : entities) any_parent = any_parent || e.parent_guid != 0u;
        if (!any_parent) return;
        // Parent index per entity; broken links and cycles are cut here.
        std::vector<int> parent_of(n, -1);
        for (usize i = 0; i < n; ++i) {
            CraftEntity& e = entities[i];
            if (e.parent_guid == 0u) continue;
            const auto it = entity_index_.find(e.parent_guid);
            if (it == entity_index_.end() || it->second == static_cast<int>(i)) {
                e.parent_guid = 0u;
                e.hier_valid = false;
                continue;
            }
            parent_of[i] = it->second;
        }
        for (usize i = 0; i < n; ++i) { // cycle check: walk up at most n steps
            int p = parent_of[i];
            for (usize steps = 0; p >= 0 && steps <= n; ++steps) {
                if (p == static_cast<int>(i)) {
                    entities[i].parent_guid = 0u;
                    entities[i].hier_valid = false;
                    parent_of[i] = -1;
                    break;
                }
                p = parent_of[static_cast<usize>(p)];
            }
        }
        // Parents before children.
        std::vector<int> depth(n, -1);
        auto depth_of = [&](auto& self, int i) -> int {
            if (depth[static_cast<usize>(i)] >= 0) return depth[static_cast<usize>(i)];
            const int p = parent_of[static_cast<usize>(i)];
            return depth[static_cast<usize>(i)] = (p < 0) ? 0 : self(self, p) + 1;
        };
        std::vector<int> order(n);
        for (usize i = 0; i < n; ++i) { order[i] = static_cast<int>(i); (void)depth_of(depth_of, static_cast<int>(i)); }
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return depth[static_cast<usize>(a)] < depth[static_cast<usize>(b)]; });

        const bool playing = !editor_mode;
        for (const int i : order) {
            CraftEntity& e = entities[static_cast<usize>(i)];
            Mat4 w = e.model_matrix();
            const int p = parent_of[static_cast<usize>(i)];
            if (p >= 0) {
                const Mat4 pw = entities[static_cast<usize>(p)].model_matrix();
                const bool moved_self = e.hier_valid && !hier_mat_equal(w, e.hier_last_world);
                const bool physics_driven = playing && e.phys.body_type == physics::BodyType::Dynamic;
                if (!e.hier_valid || moved_self || physics_driven) {
                    e.hier_local = math::inverse_affine(pw) * w;
                    e.hier_valid = true;
                } else {
                    const Mat4 nw = pw * e.hier_local;
                    if (!hier_mat_equal(nw, w)) {
                        hier_set_world(e, nw);
                        w = e.model_matrix();
                    }
                }
            } else {
                e.hier_valid = false;
            }
            e.hier_last_world = w;
        }
    }

    // Ctrl+P: parent every other selected entity to the active one (cycles skipped). Alt+P: clear parent.
    void parent_selection_to_active() {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;
        const u64 parent = ensure_entity_guid(entities[static_cast<usize>(selected)]);
        int done = 0;
        bool undo_pushed = false;
        for (const int idx : multi_selected_) {
            if (idx == selected || idx < 0 || idx >= static_cast<int>(entities.size())) continue;
            CraftEntity& c = entities[static_cast<usize>(idx)];
            const u64 cg = ensure_entity_guid(c);
            // Refuse if the new parent is this child or one of its descendants.
            bool cycle = false;
            for (u64 g = parent; g != 0u && !cycle;) {
                if (g == cg) { cycle = true; break; }
                const int gi = find_entity_by_guid(g);
                g = gi >= 0 ? entities[static_cast<usize>(gi)].parent_guid : 0u;
            }
            if (cycle || c.parent_guid == parent) continue;
            if (!undo_pushed) { push_undo("Set Parent"); undo_pushed = true; }
            c.parent_guid = parent;
            c.hier_valid = false;
            ++done;
        }
        scene_dirty = scene_dirty || done > 0;
        toast(done > 0 ? std::format("Parented {} object(s) to {}", done, entities[static_cast<usize>(selected)].name)
                       : std::string("Select children, then the parent last (Ctrl+Click), then Ctrl+P"));
    }

    void clear_parent_of_selection() {
        int done = 0;
        auto clear_one = [&](int idx) {
            if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
            CraftEntity& c = entities[static_cast<usize>(idx)];
            if (c.parent_guid == 0u) return;
            if (done == 0) push_undo("Clear Parent");
            c.parent_guid = 0u;
            c.hier_valid = false;
            ++done;
        };
        clear_one(selected);
        for (const int idx : multi_selected_) if (idx != selected) clear_one(idx);
        scene_dirty = scene_dirty || done > 0;
        if (done > 0) toast(std::format("Cleared parent of {} object(s)", done));
    }

    void sync_entity_identity() {
        // 1. GUIDs: give one to any entity without, and a new one to the later copy of a duplicated GUID
        //    (paste / copy paths), so links, ENTX records and per-GUID runtimes never mix two objects.
        std::unordered_set<u64> seen;
        seen.reserve(entities.size() * 2u);
        bool changed = entity_guid_order_.size() != entities.size();
        for (usize i = 0; i < entities.size(); ++i) {
            CraftEntity& e = entities[i];
            if (e.guid == 0u || seen.contains(e.guid)) {
                e.guid = 0u;
                do { e.guid = next_entity_guid_++; } while (e.guid == 0u || seen.contains(e.guid));
            }
            seen.insert(e.guid);
            if (e.guid >= next_entity_guid_) next_entity_guid_ = e.guid + 1u;
            if ((component_trim_tick_ & 63u) == 0u) trim_entity_components(e);
            if (!changed && entity_guid_order_[i] != e.guid) changed = true;
        }
        if (changed) {
            entity_index_.clear();
            entity_index_.reserve(entities.size() * 2u);
            entity_guid_order_.resize(entities.size());
            for (usize i = 0; i < entities.size(); ++i) {
                entity_guid_order_[i] = entities[i].guid;
                entity_index_[entities[i].guid] = static_cast<int>(i);
            }
            // 2. Selection: only when this frame's code left it untouched but the object under it changed.
            if (selected == synced_selected_ && synced_selected_guid_ != 0u &&
                entity_guid_at(selected) != synced_selected_guid_) {
                const auto it = entity_index_.find(synced_selected_guid_);
                selected = it != entity_index_.end() ? it->second : -1;
            }
            std::vector<int> cur(multi_selected_.begin(), multi_selected_.end());
            std::sort(cur.begin(), cur.end());
            if (cur == synced_multi_ && !synced_multi_guids_.empty()) {
                std::unordered_set<int> remapped;
                for (const u64 g : synced_multi_guids_) {
                    if (const auto it = entity_index_.find(g); it != entity_index_.end()) remapped.insert(it->second);
                }
                multi_selected_ = std::move(remapped);
            }
        }
        ++component_trim_tick_;
        update_entity_hierarchy();
        synced_selected_ = selected;
        synced_selected_guid_ = entity_guid_at(selected);
        synced_multi_.assign(multi_selected_.begin(), multi_selected_.end());
        std::sort(synced_multi_.begin(), synced_multi_.end());
        synced_multi_guids_.clear();
        for (const int i : synced_multi_) synced_multi_guids_.push_back(entity_guid_at(i));
    }

    // Phase 3 Multi-Select & Categorized Scene Hierarchy state
    std::unordered_set<int> multi_selected_;
    std::unordered_map<int, Vec3> gizmo_multi_starts_;
    std::array<bool, 4> hier_cat_open_{true, true, true, true}; // 0=Environment, 1=Lighting, 2=Cameras&Actors, 3=FX&Sim

    [[nodiscard]] bool is_entity_selected(int idx) const noexcept {
        return idx >= 0 && (idx == selected || multi_selected_.contains(idx));
    }

    void select_single(int idx) {
        multi_selected_.clear();
        selected = idx;
        if (idx >= 0) multi_selected_.insert(idx);
    }

    void toggle_multi_select(int idx) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        if (selected >= 0 && multi_selected_.empty()) multi_selected_.insert(selected);
        if (multi_selected_.contains(idx)) {
            multi_selected_.erase(idx);
            if (selected == idx) {
                selected = multi_selected_.empty() ? -1 : *multi_selected_.begin();
            }
        } else {
            multi_selected_.insert(idx);
            selected = idx;
        }
    }

    // Viewport box (marquee) selection: press anywhere in the viewport, drag > 6 px -> box. Shift = add, Ctrl = remove.
    bool vp_box_pending_ = false, vp_box_active_ = false;
    f32 vp_box_x0_ = 0.0f, vp_box_y0_ = 0.0f;
    int vp_box_mode_ = 0; // 0 replace, 1 add, 2 remove

    void clear_multi_select() {
        multi_selected_.clear();
        selected = -1;
    }
    std::string cb_current_folder_{};
    std::string cb_selected_rel_{};
    std::string cb_search_{};
    u32 cb_type_filter_mask_ = 0u; // 0 = All; bitmask of (1u << static_cast<u32>(AssetType)) for UE5-style smart filtering!
    std::vector<std::string> cb_history_{""};
    usize cb_history_idx_ = 0;
    f32 cb_thumb_size_ = 98.0f; // 70..130 px slider matching nova-studio.html
    bool cb_list_view_ = false;
    f32 cb_tree_scroll_ = 0.0f;
    f32 cb_grid_scroll_ = 0.0f;
    std::unordered_set<std::string> cb_collapsed_folders_;
    std::string cb_renaming_rel_{};
    std::string cb_rename_buf_{};
    bool cb_ctx_menu_open_ = false;
    Vec2 cb_ctx_menu_pos_{0.0f, 0.0f};
    std::string cb_ctx_target_rel_{};
    renderer::UiDragPayload cb_drag_{};
    Vec2 cb_drag_start_{0.0f, 0.0f};
    bool cb_drag_started_ = false;
    bool over_content_browser_ = false;
    Vec4 cb_rect_{0.0f, 0.0f, 0.0f, 0.0f};
    std::string hier_search_{};
    bool hier_root_open_ = true;
    bool show_add_menu_ = false;
    bool add_menu_opened_this_frame_ = false;
    Vec2 add_menu_pos_{0.0f, 0.0f};
    f32 ui_time_sec_ = 0.0f;
    u32 cb_audition_clip_id_ = 0;
    std::filesystem::path cb_audition_path_{};

    // ---- HDRI Library: every .hdr/.exr/.pfm under the project assets and the engine assets folder
    std::vector<std::filesystem::path> hdri_library_;
    bool hdri_library_scanned_ = false;
    void scan_hdri_library() {
        hdri_library_scanned_ = true;
        hdri_library_.clear();
        std::vector<std::filesystem::path> roots;
        std::error_code ec;
        if (!asset_vfs_.root().empty()) roots.push_back(asset_vfs_.root());
#ifdef NOVA_GUERRILLA_ASSET_DIR
        roots.emplace_back(NOVA_GUERRILLA_ASSET_DIR);
#endif
        roots.push_back(std::filesystem::current_path(ec) / "assets");
        for (const auto& root : roots) {
            if (!std::filesystem::exists(root, ec)) continue;
            for (auto it = std::filesystem::recursive_directory_iterator(
                     root, std::filesystem::directory_options::skip_permission_denied, ec);
                 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                if (it.depth() > 6) { it.disable_recursion_pending(); continue; }
                if (!it->is_regular_file(ec)) continue;
                std::string ext = it->path().extension().string();
                for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (ext != ".hdr" && ext != ".exr" && ext != ".pfm") continue;
                const auto canon = std::filesystem::weakly_canonical(it->path(), ec);
                const auto& p = ec ? it->path() : canon;
                if (std::find(hdri_library_.begin(), hdri_library_.end(), p) == hdri_library_.end()) hdri_library_.push_back(p);
            }
            ec.clear();
        }
        std::sort(hdri_library_.begin(), hdri_library_.end(),
                  [](const auto& a, const auto& b) { return a.filename().string() < b.filename().string(); });
    }

    void ensure_vfs_initialized() {
        if (vfs_initialized_) return;
        vfs_initialized_ = true;
        log_buf_.attach();
        NOVA_INFO("Studio", "NOVA Studio 1.0 initialized — Asset VFS & Output Log active");
        if (project_active && !current_project_root.empty()) {
            bind_vfs_to_project();
            return;
        }
        std::filesystem::path default_assets;
        std::error_code ec;
        // Portable-first: prefer ./assets next to the executable before compile-time dev path!
        const std::filesystem::path local_assets = std::filesystem::current_path(ec) / "assets";
        if (std::filesystem::exists(local_assets, ec)) {
            default_assets = local_assets;
        }
#ifdef NOVA_GUERRILLA_ASSET_DIR
        if (default_assets.empty() && std::filesystem::exists(NOVA_GUERRILLA_ASSET_DIR, ec)) {
            default_assets = NOVA_GUERRILLA_ASSET_DIR;
        }
#endif
        if (default_assets.empty()) {
            default_assets = local_assets;
        }
        asset_vfs_.set_root(default_assets, "Assets", false, true);
        thumb_cache_.set_disk_cache_dir(asset_vfs_.cache_dir());
        thumb_cache_.set_assets_root(asset_vfs_.root());
        cb_reset_nav();
    }

    void bind_vfs_to_project() {
        if (current_project_root.empty()) return;
        vfs_initialized_ = true;
        asset_vfs_.set_root(current_project_root / "Assets", "Assets", true, true);
        thumb_cache_.set_disk_cache_dir(asset_vfs_.cache_dir());
        thumb_cache_.set_assets_root(asset_vfs_.root());
        cb_reset_nav();
    }

    void cb_reset_nav() {
        cb_current_folder_.clear();
        cb_selected_rel_.clear();
        cb_history_.assign({""});
        cb_history_idx_ = 0;
        cb_grid_scroll_ = 0.0f;
        cb_renaming_rel_.clear();
        cb_ctx_menu_open_ = false;
    }

    void cb_navigate_to(const std::string& folder_rel, bool push_history = true) {
        if (folder_rel == cb_current_folder_) return;
        cb_current_folder_ = folder_rel;
        cb_grid_scroll_ = 0.0f;
        cb_selected_rel_.clear();
        cb_renaming_rel_.clear();
        if (push_history) {
            if (cb_history_idx_ + 1 < cb_history_.size()) {
                cb_history_.resize(cb_history_idx_ + 1);
            }
            cb_history_.push_back(folder_rel);
            cb_history_idx_ = cb_history_.size() - 1;
        }
    }

    void cb_go_back() {
        if (cb_history_idx_ > 0) {
            --cb_history_idx_;
            cb_navigate_to(cb_history_[cb_history_idx_], false);
        }
    }

    void cb_go_forward() {
        if (cb_history_idx_ + 1 < cb_history_.size()) {
            ++cb_history_idx_;
            cb_navigate_to(cb_history_[cb_history_idx_], false);
        }
    }

    bool input_reset_requested_ = false;
    // ---- NOVA RIGID BODY EMITTER PRO STATE ----
    std::unordered_map<u64, std::unique_ptr<physics::RigidBodyEmitter>> rigid_emitters_;
    bool emit_meshes_ready_ = false;
    renderer::MeshId m_emit_cube_{};
    renderer::MeshId m_emit_sphere_{};
    renderer::MeshId m_emit_cyl_{};
    renderer::MeshId m_emit_cone_{};
    renderer::MeshId m_emit_torus_{};
    bool emit_palettes_ready_ = false;
    std::array<std::array<renderer::MaterialId, 5>, 4> emit_palette_mats_{};
    bool rigid_brush_hover_valid_ = false;
    Vec3 rigid_brush_hit_pos_{0.0f, 0.0f, 0.0f};
    Vec3 rigid_brush_hit_normal_{0.0f, 1.0f, 0.0f};
    f32 rigid_brush_accum_ = 0.0f;
    struct EmitterImpactSpark {
        Vec3 pos{};
        Vec3 vel{};
        Vec3 color{1.0f, 0.72f, 0.28f};
        f32 age = 0.0f;
        f32 max_age = 0.45f;
        f32 radius = 0.045f;
        f32 seed = 1.0f;
    };
    std::vector<EmitterImpactSpark> emitter_sparks_;
    // ---- NOVA DISINTEGRATION FX STATE ----
    struct DisintegratorGpuMesh {
        renderer::MeshId mesh{};
        std::vector<renderer::Vertex> verts;
        u64 topology_ver = 0u;
        u64 visual_ver = 0u;
        physics::DisintegrationLook last_look = physics::DisintegrationLook::DesertSand;
        Vec3 last_pos{0.0f, 0.0f, 0.0f};
        Vec3 last_rot{0.0f, 0.0f, 0.0f};
        Vec3 last_scl{1.0f, 1.0f, 1.0f};
        u32 grain_count = 0u;
    };
    std::unordered_map<u64, std::unique_ptr<physics::DisintegrationSystem>> disintegrators_;
    std::unordered_map<u64, DisintegratorGpuMesh> dis_gpu_meshes_;
    bool dis_mats_ready_ = false;
    std::array<std::array<renderer::MaterialId, 4>, 5> dis_look_mats_{};
    std::vector<EmitterImpactSpark> dis_mist_particles_;

    // ---- UNIVERSAL EYEDROPPER (SUCTION PICKER) & SMART TAG DROPDOWN STATE ----
    EyedropperMode eyedropper_mode_ = EyedropperMode::None;
    int eyedropper_owner_idx_ = -1;
    int eyedropper_hover_idx_ = -1;
    bool eyedropper_started_this_frame_ = false;
    bool show_tag_dropdown_ = false;
    bool tag_dropdown_opened_this_frame_ = false;
    Vec2 tag_dropdown_pos_{0.0f, 0.0f};
    f32 tag_dropdown_w_ = 196.0f;
    bool show_layer_dropdown_ = false;
    bool layer_dropdown_opened_this_frame_ = false;
    Vec2 layer_dropdown_pos_{0.0f, 0.0f};
    f32 layer_dropdown_w_ = 152.0f;

    // ---- ROSE De mai LUXURY RAY-TRACED SHOWCASE STATE ----
    bool rose_active_ = false;
    bool rose_prop_live_ = false;
    Vec3 rose_prop_prev_pos_{0.0f, 0.0f, 0.0f};
    Vec3 rose_prop_prev_vel_{0.0f, 0.0f, 0.0f};
    math::Quat rose_prop_prev_q_{0.0f, 0.0f, 0.0f, 1.0f};
    u32 rose_prop_group_id_ = 0u;
    bool rose_res_ready_ = false;
    bool rose_ui_hidden_ = false;
    bool rose_cinematic_tour_ = true;
    f32 rose_tour_timer_ = 0.0f;
    f32 rose_scale_ = 0.78f;
    Vec3 rose_origin_{0.0f, 0.88f, 0.0f};
    int rose_light_mode_ = 0;
    int rose_hdri_uploaded_mode_ = -1;
    std::array<renderer::HdriImage, 4> rose_hdri_{};
    int rose_cam_preset_ = 0;
    f32 rose_cam_theta_ = 0.56f;
    f32 rose_cam_phi_ = 1.04f;
    f32 rose_cam_zoom_ = 0.92f;
    Vec3 rose_cam_tgt_{0.0f, 0.56f, 0.0f};
    f32 rose_studio_az_deg_ = 0.0f;
    f32 rose_bg_bright_ = 1.0f;
    f32 rose_sun_az_deg_ = 215.0f;
    f32 rose_sun_el_deg_ = 34.0f;
    f32 rose_sun_exp_ = 0.95f;
    f32 rose_sun_sat_ = 1.15f;
    f32 rose_fill_ml_ = 84.0f;

    guerrilla::rose::RosePhysics rose_phys_{};
    guerrilla::rose::RoseMistSystem rose_mist_{};
    std::vector<renderer::Vertex> rose_liquid_verts_;
    std::vector<renderer::Vertex> rose_bubble_verts_;

    renderer::MeshId m_rose_glass_{};
    renderer::MeshId m_rose_tube_{};
    renderer::MeshId m_rose_collar_{};
    renderer::MeshId m_rose_atomizer_{};
    renderer::MeshId m_rose_cap_skirt_{};
    renderer::MeshId m_rose_cap_knurl_{};
    renderer::MeshId m_rose_cap_bevel_{};
    renderer::MeshId m_rose_cap_medallion_{};
    renderer::MeshId m_rose_label_{};
    renderer::MeshId m_rose_cyc_{};
    renderer::MeshId m_rose_liquid_dyn_{};
    renderer::MeshId m_rose_bubbles_dyn_{};

    renderer::MaterialId mat_rose_chrome_{};
    renderer::MaterialId mat_rose_gunmetal_{};
    renderer::MaterialId mat_rose_atomizer_{};
    renderer::MaterialId mat_rose_knurl_{};
    renderer::MaterialId mat_rose_medallion_{};
    renderer::MaterialId mat_rose_label_{};
    renderer::MaterialId mat_rose_liquid_{};
    std::array<renderer::MaterialId, 4> mat_rose_backdrop_{};

    int rose_cyc_idx_ = -1;
    std::array<int, 7> rose_body_idx_{-1, -1, -1, -1, -1, -1, -1};
    std::array<int, 4> rose_cap_idx_{-1, -1, -1, -1};
    std::array<int, 6> rose_light_idx_{-1, -1, -1, -1, -1, -1};

    std::shared_ptr<const audio::AudioClip> rose_sfx_cap_open_;
    std::shared_ptr<const audio::AudioClip> rose_sfx_cap_close_;
    std::shared_ptr<const audio::AudioClip> rose_sfx_spritz_;

    // ---- PRO TERRAIN SCULPT & PAINT RUNTIME STATE ----
    std::unordered_map<u64, TerrainRuntime> terrain_runtimes_;
    std::unordered_map<u64, std::vector<u8>> pending_terrains_;
    TerrainSculptState terrain_sculpt_{};
    nova::studio::TutorialSystem tutorial_{};
    bool tutorial_courses_loaded_ = false;
    nova::studio::CommandPalette cmd_palette_{};

    void audition_audio_file(const std::filesystem::path& path) {
        ensure_weapon_audio_loaded();
        auto clip = load_wav_clip(path);
        if (!clip) {
            toast("Unsupported audio file: " + path.filename().string());
            return;
        }
        cb_audition_path_ = path;
        audio::AudioSource src{};
        src.gain = 0.88f;
        src.pitch = 1.0f;
        src.spatial_blend = 0.0f; // clean stereo audition preview
        src.reverb_send = 0.0f;
        src.bus = audio::AudioBus::Ui;
        (void)audio_world_.play(std::move(clip), src);
        toast("Playing audio: " + path.filename().string());
    }
};

} // namespace nova::craft
