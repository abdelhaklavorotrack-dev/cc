    // =========================================================================
    // NOVA GAME UI STUDIO — HTML / CSS / PNG / JPG -> 500-FPS VULKAN UI MODULE
    // Features:
    //   - Paste HTML directly from Clipboard (AI / Figma / CodePen) & auto-bake!
    //   - Import .html files & PNG/JPG/BMP/TGA dynamic icons into assets/ui/
    //   - 1-Click "Copy NOVA UI AI Prompt" (complete NOVA-HTML SDK specification)
    //   - Auto Hot-Reload when editing HTML in VS Code / external editor
    //   - Live Overlay Preview right over the 3D Editor Viewport (zero Play wait!)
    //   - Live Sandbox Tester for World Notifications, Killfeed & 3D World Markers!
    // =========================================================================

    struct GameUiStudioRequest {
        bool bake_html = false;
        bool load_manifest = false;
        int target_slot = 0; // 0 = Game HUD (hud_ui), 1 = Main Menu (web_ui)
        std::string path{};

        bool push_notif = false;
        std::string notif_title{};
        std::string notif_sub{};
        std::string notif_channel = "toast";
        std::string notif_icon{};
        Vec4 notif_accent{0.96f, 0.76f, 0.30f, 1.0f};
        f32 notif_duration = 3.8f;
        bool clear_notifs = false;

        bool toggle_panel_req = false;
        std::string panel_name{};

        bool clear_markers = false;

        // Step 1 Visual Layout Editor commands (zero HTML re-bake!)
        bool save_layout = false;
        bool undo_layout = false;
        bool redo_layout = false;
        bool select_widget_delta = false;
        int select_delta = 0;
        bool apply_widget_props = false;
        f32 edit_x = 0.0f, edit_y = 0.0f, edit_w = 0.0f, edit_h = 0.0f;
        f32 edit_anchor_x = 0.5f, edit_anchor_y = 0.5f, edit_font_size = 15.0f;
        bool add_radial_bar = false;
        bool add_text_input = false;
        bool add_grid_inventory = false;
        bool add_minimap = false;
        bool delete_selected_widget = false;
    };

    struct GameUiWorldPin {
        std::string id;
        std::string template_name = "interact";
        int entity_idx = -1;
        Vec3 fallback_pos{0.0f, 1.5f, 0.0f};
        f32 offset_y = 1.6f;
        std::string title;
        f32 progress01 = -1.0f;
        std::string icon_path;
        Vec4 accent{0.24f, 0.86f, 1.0f, 1.0f};
        bool clamp_to_edge = false;
    };

    struct PendingScriptUiCmd {
        enum class Kind : u8 { Notify = 0, ShowPanel, HidePanel, WorldMarker, ClearMarkers };
        Kind kind = Kind::Notify;
        std::string a{}; // title / panel / marker_id
        std::string b{}; // subtitle / template_name
        std::string c{}; // channel / marker_title
        std::string d{}; // icon_path
        Vec3 pos{0.0f, 0.0f, 0.0f};
        f32 scalar = 3.8f; // duration or progress01
        bool flag = false; // clamp_to_edge
    };

    struct GameUiStudioState {
        int target_slot = 0; // 0 = HUD, 1 = Main Menu
        bool live_preview_in_editor = false; // Optional 3D Viewport mirror (only when non-overlapping, e.g. Split mode)
        bool edit_layout_mode = true;        // Direct Figma/UMG-style drag/resize/anchor editing inside Real Canvas!
        bool canvas_visible = false;         // Set each frame when Game UI Studio's Real Canvas pane is visible
        Vec4 canvas_rect{0.0f, 0.0f, 0.0f, 0.0f};      // Zoomed/panned 16:9 Real Canvas artboard rect
        Vec4 canvas_clip_rect{0.0f, 0.0f, 0.0f, 0.0f}; // Strict isolated viewport scissor around Real Canvas
        f32 canvas_zoom = 1.0f;              // 0.35x .. 3.0x (1.0 = Fit)
        Vec2 canvas_pan{0.0f, 0.0f};         // Pan offset in pixels
        bool canvas_panning = false;
        Vec2 canvas_pan_anchor{0.0f, 0.0f};
        bool canvas_show_grid = true;        // Show subtle design grid + 90% title-safe guide on Real Canvas
        int right_panel_tab = 0;             // 0 = Inspector & Layout, 1 = Live Tester
        int compact_bottom_tab = 0;          // Narrow-window mode: 0 = Inspector, 1 = Library, 2 = Tester
        bool layout_capturing_pointer = false; // True when pointer hovers/drags a UI widget in Edit Layout mode
        bool layout_dirty = false;
        bool can_undo_layout = false;
        bool can_redo_layout = false;
        usize undo_count = 0;
        usize redo_count = 0;
        int selected_widget_idx = -1;
        std::string selected_widget_id{};
        std::string selected_widget_kind{};
        std::string selected_widget_panel{};
        f32 sel_x = 0.0f, sel_y = 0.0f, sel_w = 0.0f, sel_h = 0.0f;
        f32 sel_anchor_x = 0.5f, sel_anchor_y = 0.5f, sel_font_size = 15.0f;
        bool auto_hot_reload = true;
        std::string custom_name = "custom_hud";
        std::string notif_title = "SECTOR ALPHA DISCOVERED";
        std::string notif_sub = "+250 XP  |  Fast Travel Unlocked";
        int notif_channel_idx = 0; // 0 = toast, 1 = killfeed
        std::string dynamic_icon_path = "assets/ui/nova_icon.png";
        std::unordered_map<std::string, std::string> dynamic_images{};
        std::unordered_map<std::string, std::string> input_vars{{"player.name", "Warden"}};
        // Live Inventory / Shop / Quest dynamic lists (bound to data-nova-grid / data-nova-list & Lua nova.ui_list_*!)
        std::unordered_map<std::string, std::vector<renderer::WebUiBindings::ListItem>> dynamic_lists{
            {"inventory", {
                {"ak74m", "AK-74M", "5.45mm Tactical Rifle", "EQ", "", {0.96f, 0.74f, 0.28f, 1.0f}, 0.92f, true, false},
                {"medkit", "Medkit", "Restores +50 HP", "x3", "", {0.26f, 0.88f, 0.56f, 1.0f}, -1.0f, false, false},
                {"ammo_545", "5.45 Ammo", "Armor-Piercing Rounds", "x120", "", {0.24f, 0.84f, 0.98f, 1.0f}, -1.0f, false, false},
                {"grenade", "Frag M67", "High-Explosive Grenade", "x2", "", {0.96f, 0.36f, 0.30f, 1.0f}, -1.0f, false, false},
                {"keycard", "Keycard A", "Sector Alpha Access", "KEY", "", {0.72f, 0.52f, 1.00f, 1.0f}, -1.0f, false, false},
                {"battery", "Cell Pack", "Flashlight + Drone Power", "x4", "", {0.98f, 0.84f, 0.34f, 1.0f}, 0.65f, false, false},
            }},
            {"quests", {
                {"q_main", "Secure the Courtyard", "Eliminate hostiles & reach the gate", "ACTIVE", "", {0.96f, 0.76f, 0.28f, 1.0f}, 0.50f, true, false},
                {"q_intel", "Recover Intel Drive", "Optional bonus objective (+250 XP)", "0/1", "", {0.24f, 0.86f, 0.98f, 1.0f}, 0.0f, false, false},
            }},
        };
        std::string active_hud_html{};
        std::string active_menu_html{};
        std::string active_hud_manifest{};
        std::string active_menu_manifest{};
        std::string hud_status = "Ready";
        std::string menu_status = "Ready";
        usize hud_widgets = 0;
        usize menu_widgets = 0;
        u32 hud_atlas_w = 0, hud_atlas_h = 0;
        u32 menu_atlas_w = 0, menu_atlas_h = 0;
        std::vector<std::string> html_files;
        f32 last_scan_t = -10.0f;
        std::vector<GameUiWorldPin> world_pins;
        std::vector<PendingScriptUiCmd> script_ui_queue;
        GameUiStudioRequest req{};
    };

    GameUiStudioState game_ui_studio_{};

    void set_game_ui_dynamic_image(std::string_view slot_id, std::string_view img_path) {
        if (slot_id.empty()) return;
        game_ui_studio_.dynamic_images[std::string(slot_id)] = std::string(img_path);
        if (slot_id == "bp.WeaponIcon" || slot_id == "ui.icon") {
            game_ui_studio_.dynamic_icon_path = std::string(img_path);
        }
    }
    [[nodiscard]] bool resolve_game_ui_dynamic_image(std::string_view slot_id, std::string& out) const {
        if (auto it = game_ui_studio_.dynamic_images.find(std::string(slot_id)); it != game_ui_studio_.dynamic_images.end()) {
            out = it->second;
            return !out.empty();
        }
        if ((slot_id == "bp.WeaponIcon" || slot_id == "ui.icon") && !game_ui_studio_.dynamic_icon_path.empty()) {
            out = game_ui_studio_.dynamic_icon_path;
            return true;
        }
        return false;
    }

    [[nodiscard]] bool is_game_ui_studio_open() const noexcept { return win_game_ui_studio_.open; }
    [[nodiscard]] bool is_pointer_over_floating_ui(f32 px, f32 py, f32 sc) const noexcept {
        return pointer_over_floating_window(px, py, sc);
    }
    // True ONLY when the 3D Viewport is genuinely unobstructed by Game UI Studio (e.g. Split mode or closed),
    // guaranteeing that a 3D Viewport HUD/Menu overlay can NEVER bleed on top of the Game UI Studio window!
    [[nodiscard]] bool can_sync_3d_viewport_without_overlap() const noexcept {
        if (is_viewport_occluded()) return false;
        if (!win_game_ui_studio_.open || win_game_ui_studio_.minimized) return true;
        if (win_game_ui_studio_.docked) return dock_split_mode_;
        // Floating window: safe only if it does not intersect main_viewport_rect
        const f32 sc = std::clamp(os_ui_scale_, 0.72f, 1.40f);
        const f32 wx0 = win_game_ui_studio_.x;
        const f32 wy0 = win_game_ui_studio_.y;
        const f32 wx1 = wx0 + win_game_ui_studio_.w * sc;
        const f32 wy1 = wy0 + win_game_ui_studio_.h * sc;
        const bool overlaps =
            (wx0 < main_viewport_rect.x + main_viewport_rect.z) && (wx1 > main_viewport_rect.x) &&
            (wy0 < main_viewport_rect.y + main_viewport_rect.w) && (wy1 > main_viewport_rect.y);
        return !overlaps;
    }

    [[nodiscard]] std::vector<renderer::WebUiBindings::MinimapBlip> collect_minimap_blips() const {
        std::vector<renderer::WebUiBindings::MinimapBlip> blips;
        blips.reserve(ai_npcs_.size() + game_ui_studio_.world_pins.size() + 16u);
        for (const auto& a : ai_npcs_) {
            if (!a || !a->brain.alive()) continue;
            blips.push_back({a->sys.state.feet_pos, {0.96f, 0.28f, 0.24f, 1.0f}, 4.5f, false});
        }
        for (const auto& e : entities) {
            if (!e.visible) continue;
            if (e.kind == EntityKind::PointLight) {
                blips.push_back({e.world_center(), {0.98f, 0.82f, 0.34f, 0.72f}, 2.4f, false});
            } else if (e.kind == EntityKind::PlayerPawn || !e.script_path.empty()) {
                blips.push_back({e.world_center(), {0.26f, 0.88f, 0.76f, 0.90f}, 3.4f, false});
            }
        }
        for (const auto& pin : game_ui_studio_.world_pins) {
            Vec3 wp = pin.fallback_pos;
            if (pin.entity_idx >= 0 && static_cast<usize>(pin.entity_idx) < entities.size()) {
                wp = entities[static_cast<usize>(pin.entity_idx)].world_center();
            }
            blips.push_back({wp, pin.accent, 4.5f, true});
        }
        return blips;
    }

    void open_game_ui_studio(bool dock_split = false) {
        win_game_ui_studio_.open = true;
        win_game_ui_studio_.minimized = false;
        win_game_ui_studio_.z_order = ++floating_z_counter_;
        scan_game_ui_html_files();
        if (dock_split) {
            dock_window_as_tab(12, true);
        }
    }

    [[nodiscard]] std::filesystem::path game_ui_assets_dir() const {
        std::error_code ec;
        std::filesystem::path d = std::filesystem::path("assets/ui");
        if (std::filesystem::exists(d, ec)) return d;
        std::filesystem::path fb = std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "ui";
        if (std::filesystem::exists(fb, ec)) return fb;
        std::filesystem::create_directories(d, ec);
        return d;
    }

    void scan_game_ui_html_files() {
        game_ui_studio_.html_files.clear();
        const auto dir = game_ui_assets_dir();
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec)) return;
        for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
            if (!de.is_regular_file()) continue;
            std::string ext = de.path().extension().string();
            for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".html" || ext == ".htm") {
                game_ui_studio_.html_files.push_back(de.path().generic_string());
            }
        }
        std::sort(game_ui_studio_.html_files.begin(), game_ui_studio_.html_files.end());
        game_ui_studio_.last_scan_t = ui_time_sec_;
    }

    [[nodiscard]] static std::string build_nova_ui_ai_prompt() {
        return
            "Create a single self-contained 1920x1080 HTML/CSS game UI file for NOVA-LuminaRT Engine (NOVA-WebUI).\n"
            "Rules:\n"
            "1. Canvas: html,body { margin:0; width:1920px; height:1080px; overflow:hidden; background:transparent; }\n"
            "2. Static cards/frames: add data-nova-static=\"card_name\" on background panels/cards.\n"
            "3. Live dynamic text: data-nova-text=\"pawn.health\" | \"pawn.stamina\" | \"pawn.speed\" | \"bp.Ammo\" | \"bp.Score\"\n"
            "4. Live progress bars (CSS color = fill): data-nova-bar=\"pawn.health01\" | \"pawn.stamina01\" | \"bp.Ammo\" min=\"0\" max=\"30\"\n"
            "5. Dynamic PNG/JPG image slot: data-nova-img=\"bp.WeaponIcon\" data-fallback=\"nova_icon.png\" data-fit=\"contain\"\n"
            "6. World Notifications feed (slide+fade auto-stack): data-nova-notify=\"toast\" data-max-items=\"4\" data-stack=\"down\" data-gap=\"10\"\n"
            "   (also supports data-nova-notify=\"killfeed\" for combat/event feed)\n"
            "7. 3D World-Space Markers (projected over 3D entities): data-nova-world=\"interact\" or data-nova-world=\"enemy_hp\"\n"
            "8. Overlay panels toggled by Blueprint/Lua: data-nova-panel=\"pause\" (with display:none by default)\n"
            "9. Buttons: <button data-nova-cmd=\"play|resume|quit|bp:CustomEvent\" data-nova-open=\"panel\" data-nova-close=\"panel\">\n"
            "10. Use absolute positioning (left/top/width/height in px), crisp dark translucent glass cards, high contrast typography, and NO external CDN dependencies.\n"
            "11. Game flow text: data-nova-text=\"game.lives\" | \"game.time\" | \"game.checkpoint\" | \"game.message\" | \"save.slot1\" | \"save.latest\"\n"
            "12. Game menus (HUD): panels data-nova-panel=\"pause\" | \"victory\" | \"gameover\" open by themselves; buttons data-nova-cmd=\"resume|retry|restart_level|checkpoint|continue|save_game:slot1|load_game:slot1|main_menu|quit_game\"\n"
            "13. Main menu buttons: data-nova-cmd=\"new_game|continue|load_game:auto|quit\"\n"
            "14. Live Text Input box: <input data-nova-input=\"player.name\" placeholder=\"Enter Name...\" maxlength=\"32\" data-nova-cmd=\"bp:SubmitName\">\n"
            "15. Live Radial / Circular Progress Bar: <div data-nova-radial=\"pawn.stamina01\" min=\"0\" max=\"1\" data-thickness=\"8\" data-start-deg=\"-90\" data-show-value=\"true\"></div>\n"
            "16. Scrollable Inventory Grid / Quest List (with drag-swap & tooltips): <div data-nova-grid=\"inventory\" data-cols=\"4\" data-cell-h=\"72\" data-gap=\"8\" data-drag-swap=\"true\" data-nova-cmd=\"bp:UseItem\"></div> (or data-nova-list=\"quests\" for 1-col list)\n"
            "17. Live Tactical Minimap / RenderTarget Viewport: <div data-nova-viewport=\"minimap\" data-range=\"45\" data-circular=\"true\"></div>\n"
            "18. UI Entrance Motion & Arabic RTL: add data-nova-anim=\"fade|slide_left|slide_right|slide_up|pop\" to panels/widgets; native Arabic UTF-8 RTL text shapes & renders automatically in all text/toast/button slots, and Gamepad D-Pad/Stick spatial focus works automatically.\n";
    }

    void draw_game_ui_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui,
                                    const platform::Input& input, f32 sc, bool focused, bool lmb_dbl) {
        const auto& theme = renderer::kNovaStudioTheme;
        if (!uictx.begin_floating_window(win_game_ui_studio_, "NOVA Game UI Studio  (HTML / CSS / PNG -> Vulkan)",
                                         renderer::UiIcon::Layers, theme.accent, floating_z_counter_,
                                         focused, lmb_dbl, 0.0f)) {
            return;
        }
        if (ui_time_sec_ - game_ui_studio_.last_scan_t > 2.5f) {
            scan_game_ui_html_files();
        }

        const f32 cx = uictx.x;
        const f32 cy = uictx.y;
        const f32 cw = uictx.w;
        const f32 ch = std::max(260.0f * sc, (win_game_ui_studio_.y + win_game_ui_studio_.h) * sc - cy - 6.0f * sc);
        const Vec4 col_bg = theme.well;
        const Vec4 col_card = theme.card;
        const Vec4 col_bdr = theme.border;
        const Vec4 col_txt = theme.text;
        const Vec4 col_mut = theme.muted_text;
        const Vec4 col_acc = theme.accent;
        const Vec4 col_grn = theme.positive;
        const Vec4 col_amb = theme.warning;
        const Vec4 col_dng = theme.danger;
        const Vec4 col_cyn{0.22f, 0.86f, 0.96f, 1.0f};

        // ---- 1. Top Control Strip: Target Slot | Edit/Interact Mode | Grid | 3D Preview | Hot-Reload | Copy AI Prompt ----
        const f32 bar_h = 34.0f * sc;
        ui.rect_rounded(cx, cy, cw, bar_h, 6.0f * sc, col_bg, col_bdr, 1.0f * sc);
        f32 bx = cx + 6.0f * sc;
        const f32 by = cy + 4.0f * sc;
        const f32 bh = bar_h - 8.0f * sc;

        if (uictx.button_at(bx, by, 80.0f * sc, bh, "Game HUD", game_ui_studio_.target_slot == 0, col_cyn, 10.2f,
                            "Design & edit the In-Game HUD (hud_ui) inside the Real Canvas")) {
            game_ui_studio_.target_slot = 0;
        }
        bx += 84.0f * sc;
        if (uictx.button_at(bx, by, 82.0f * sc, bh, "Main Menu", game_ui_studio_.target_slot == 1, col_acc, 10.2f,
                            "Design & edit the Fullscreen Main Menu (web_ui) inside the Real Canvas")) {
            game_ui_studio_.target_slot = 1;
        }
        bx += 88.0f * sc;
        if (uictx.button_at(bx, by, 102.0f * sc, bh,
                            game_ui_studio_.edit_layout_mode ? "Mode: Edit" : "Mode: Test",
                            game_ui_studio_.edit_layout_mode,
                            game_ui_studio_.edit_layout_mode ? col_cyn : col_grn, 10.0f,
                            "Edit = drag/8-handle resize/re-anchor widgets on Canvas | Test = click buttons/inputs/grid live")) {
            game_ui_studio_.edit_layout_mode = !game_ui_studio_.edit_layout_mode;
        }
        bx += 106.0f * sc;
        if (uictx.button_at(bx, by, 58.0f * sc, bh, "Grid",
                            game_ui_studio_.canvas_show_grid, col_mut, 9.8f,
                            "Toggle 16:9 blueprint design grid & 90% safe-area guides on Canvas")) {
            game_ui_studio_.canvas_show_grid = !game_ui_studio_.canvas_show_grid;
        }
        bx += 62.0f * sc;
        if (can_sync_3d_viewport_without_overlap()) {
            if (uictx.button_at(bx, by, 92.0f * sc, bh,
                                game_ui_studio_.live_preview_in_editor ? "3D Sync: ON" : "3D Sync: OFF",
                                game_ui_studio_.live_preview_in_editor, col_grn, 9.8f,
                                "Also mirror this UI live over the adjacent 3D Viewport (Split mode — zero overlap)")) {
                game_ui_studio_.live_preview_in_editor = !game_ui_studio_.live_preview_in_editor;
            }
            bx += 96.0f * sc;
        }
        if (uictx.button_at(bx, by, 86.0f * sc, bh,
                            game_ui_studio_.auto_hot_reload ? "Hot-Reload" : "Hot-Rel: OFF",
                            game_ui_studio_.auto_hot_reload, col_amb, 9.8f,
                            "Automatically re-bake when the active .html file is saved externally")) {
            game_ui_studio_.auto_hot_reload = !game_ui_studio_.auto_hot_reload;
        }

        // Right-aligned golden AI Prompt helper button
        const f32 prompt_w = 122.0f * sc;
        if (cx + cw - prompt_w - 6.0f * sc > bx + 90.0f * sc) {
            if (uictx.button_at(cx + cw - prompt_w - 6.0f * sc, by, prompt_w, bh, "Copy AI Prompt",
                                true, col_amb, 10.0f,
                                "Copy NOVA-HTML SDK specification to paste into any AI to generate ready-to-use Game UI HTML")) {
                if (copy_utf8_to_clipboard(build_nova_ui_ai_prompt())) {
                    toast("Copied NOVA-HTML SDK Prompt! Paste into AI -> then click 'Paste HTML & Bake'.");
                } else {
                    toast("Could not access clipboard.");
                }
            }
        }

        // Active runtime telemetry
        const bool is_hud = (game_ui_studio_.target_slot == 0);
        const std::string& cur_html = is_hud ? game_ui_studio_.active_hud_html : game_ui_studio_.active_menu_html;
        const std::string cur_fname = cur_html.empty() ? "(none)" : std::filesystem::path(cur_html).filename().string();
        const usize cur_wcnt = is_hud ? game_ui_studio_.hud_widgets : game_ui_studio_.menu_widgets;
        const u32 cur_aw = is_hud ? game_ui_studio_.hud_atlas_w : game_ui_studio_.menu_atlas_w;
        const u32 cur_ah = is_hud ? game_ui_studio_.hud_atlas_h : game_ui_studio_.menu_atlas_h;

        // Reusable pane drawers so both Wide 3-Pane (UMG/Figma) & Compact Split layouts share identical zero-overlap UI!
        auto draw_library_pane = [&](f32 px, f32 py, f32 pw, f32 ph) {
            ui.rect_rounded(px, py, pw, ph, 6.0f * sc, col_bg, col_bdr, 1.0f * sc);
            ui.push_clip(px + 2.0f, py + 2.0f, pw - 4.0f, ph - 4.0f);
            const f32 lx = px + 8.0f * sc;
            const f32 lw = pw - 16.0f * sc;
            f32 ly = py + 8.0f * sc;

            ui.rect_rounded(lx, ly, lw, 42.0f * sc, 5.0f * sc, col_card, renderer::ui_alpha(is_hud ? col_cyn : col_acc, 0.55f), 1.0f * sc);
            ui.text(lx + 8.0f * sc, ly + 5.0f * sc,
                    renderer::ui_fit_label(ui, std::format("{}: {}", is_hud ? "HUD" : "MENU", cur_fname), 10.2f * sc, lw - 16.0f * sc),
                    10.2f * sc, is_hud ? col_cyn : col_acc);
            ui.text(lx + 8.0f * sc, ly + 22.0f * sc,
                    renderer::ui_fit_label(ui, std::format("{} widgets | {}x{} Atlas", cur_wcnt, cur_aw, cur_ah), 9.0f * sc, lw - 16.0f * sc),
                    9.0f * sc, col_mut);
            ly += 48.0f * sc;

            ui.text(lx, ly, "HTML / PNG PIPELINE", 9.4f * sc, col_amb);
            ly += 14.0f * sc;
            (void)uictx.text_input_box(9720u, lx, ly, lw, 22.0f * sc,
                                       game_ui_studio_.custom_name, "custom_hud", input, focused_text_id,
                                       true, nullptr, ui_time_sec_);
            ly += 25.0f * sc;
            if (uictx.button_at(lx, ly, lw, 23.0f * sc, "+ Paste HTML & Bake", true, col_grn, 9.8f,
                                "Saves clipboard HTML to assets/ui/<name>.html, compiles to Vulkan Atlas, and loads live!")) {
                const std::string clip = paste_utf8_from_clipboard();
                if (clip.find('<') == std::string::npos || clip.size() < 24u) {
                    toast("Clipboard does not contain valid HTML! Copy HTML code first.");
                } else {
                    std::string stem = game_ui_studio_.custom_name.empty() ? "custom_hud" : game_ui_studio_.custom_name;
                    for (char& c : stem) {
                        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) c = '_';
                    }
                    const auto out_p = game_ui_assets_dir() / (stem + ".html");
                    std::ofstream ofs(out_p, std::ios::binary);
                    if (ofs) {
                        ofs.write(clip.data(), static_cast<std::streamsize>(clip.size()));
                        ofs.close();
                        game_ui_studio_.req.bake_html = true;
                        game_ui_studio_.req.target_slot = game_ui_studio_.target_slot;
                        game_ui_studio_.req.path = out_p.generic_string();
                        scan_game_ui_html_files();
                        toast("Saved & baking " + out_p.filename().string() + "...");
                    } else {
                        toast("Failed writing HTML file: " + out_p.string());
                    }
                }
            }
            ly += 27.0f * sc;

            const f32 bw2 = (lw - 4.0f * sc) * 0.5f;
            if (uictx.button_at(lx, ly, bw2, 22.0f * sc, "Import HTML", false, col_acc, 9.2f,
                                "Import an existing HTML file into assets/ui/ and bake to Vulkan")) {
                const auto p = open_html_file_dialog();
                if (!p.empty()) {
                    const auto dst = game_ui_assets_dir() / p.filename();
                    std::error_code ec;
                    if (std::filesystem::weakly_canonical(p, ec) != std::filesystem::weakly_canonical(dst, ec)) {
                        std::filesystem::copy_file(p, dst, std::filesystem::copy_options::overwrite_existing, ec);
                    }
                    game_ui_studio_.req.bake_html = true;
                    game_ui_studio_.req.target_slot = game_ui_studio_.target_slot;
                    game_ui_studio_.req.path = (std::filesystem::exists(dst, ec) ? dst : p).generic_string();
                    scan_game_ui_html_files();
                }
            }
            if (uictx.button_at(lx + bw2 + 4.0f * sc, ly, bw2, 22.0f * sc, "Import Icon", false, col_cyn, 9.2f,
                                "Import a PNG/JPG icon into assets/ui/icons/ for dynamic image slots")) {
                const auto p = open_ui_image_file_dialog();
                if (!p.empty()) {
                    const auto idir = game_ui_assets_dir() / "icons";
                    std::error_code ec;
                    std::filesystem::create_directories(idir, ec);
                    const auto dst = idir / p.filename();
                    std::filesystem::copy_file(p, dst, std::filesystem::copy_options::overwrite_existing, ec);
                    game_ui_studio_.dynamic_icon_path = dst.generic_string();
                    toast("Imported UI Image -> " + dst.filename().string());
                }
            }
            ly += 25.0f * sc;
            if (uictx.button_at(lx, ly, bw2, 21.0f * sc, "Re-Bake", false, col_amb, 9.2f,
                                "Recompile the active .html file immediately")) {
                if (!cur_html.empty()) {
                    game_ui_studio_.req.bake_html = true;
                    game_ui_studio_.req.target_slot = game_ui_studio_.target_slot;
                    game_ui_studio_.req.path = cur_html;
                } else {
                    toast("Select an HTML file from the library below first.");
                }
            }
            if (uictx.button_at(lx + bw2 + 4.0f * sc, ly, bw2, 21.0f * sc, "Edit HTML", false, col_mut, 9.2f,
                                "Open active .html in system code editor (edits auto-reload)")) {
                if (!cur_html.empty()) {
#ifdef _WIN32
                    ShellExecuteA(nullptr, "open", cur_html.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
                    toast("Opened " + cur_fname + " — save changes to Auto Hot-Reload!");
                }
            }
            ly += 24.0f * sc;
            if (uictx.button_at(lx, ly, lw, 20.0f * sc, "Open assets/ui/ Folder", false, col_mut, 9.0f)) {
                open_folder_in_explorer(game_ui_assets_dir());
            }
            ly += 26.0f * sc;

            ui.text(lx, ly, std::format("HTML LIBRARY ({})", game_ui_studio_.html_files.size()), 9.4f * sc, col_cyn);
            ly += 15.0f * sc;
            for (const std::string& hf : game_ui_studio_.html_files) {
                if (ly + 24.0f * sc > py + ph - 4.0f * sc) break;
                const std::filesystem::path hp(hf);
                const std::string fn = hp.filename().string();
                const bool is_cur = (!cur_html.empty() && std::filesystem::path(cur_html).filename() == hp.filename());
                const f32 load_w = 56.0f * sc;
                ui.rect_rounded(lx, ly, lw, 22.0f * sc, 4.0f * sc,
                                is_cur ? renderer::ui_tint(col_card, col_grn, 0.16f) : col_card,
                                is_cur ? col_grn : col_bdr, 1.0f * sc);
                ui.text(lx + 6.0f * sc, ly + 5.0f * sc,
                        renderer::ui_fit_label(ui, fn, 9.4f * sc, lw - load_w - 10.0f * sc),
                        9.4f * sc, is_cur ? col_grn : col_txt);
                if (uictx.button_at(lx + lw - load_w - 2.0f * sc, ly + 2.0f * sc, load_w, 18.0f * sc,
                                    is_cur ? "Bake" : "Load", is_cur, col_acc, 8.8f)) {
                    game_ui_studio_.req.bake_html = true;
                    game_ui_studio_.req.target_slot = game_ui_studio_.target_slot;
                    game_ui_studio_.req.path = hf;
                    toast("Loading & baking " + fn + "...");
                }
                ly += 25.0f * sc;
            }
            ui.pop_clip();
        };

        auto draw_canvas_pane = [&](f32 px, f32 py, f32 pw, f32 ph) {
            const bool test_mode = !game_ui_studio_.edit_layout_mode;
            // Outer dedicated Canvas Studio surface (isolated from all panels & toolbars!)
            ui.rect_rounded(px, py, pw, ph, 6.0f * sc,
                            test_mode ? Vec4{0.014f, 0.019f, 0.028f, 1.0f} : Vec4{0.028f, 0.036f, 0.050f, 1.0f},
                            test_mode ? renderer::ui_alpha(col_grn, 0.55f) : col_bdr, 1.0f * sc);

            // Compact Canvas Header Toolbar: Quick-Add | Undo/Redo | Zoom (- / 100% / +) | Save Layout
            const f32 cth = 28.0f * sc;
            ui.rect_rounded(px + 2.0f, py + 2.0f, pw - 4.0f, cth, 4.0f * sc, col_bg, col_bdr, 0.8f * sc);
            f32 cbx = px + 6.0f * sc;
            const f32 cby = py + 5.0f * sc;
            const f32 cbh = cth - 6.0f * sc;

            // Right-side controls first so we know exact width left for quick-add buttons
            const f32 save_w = 78.0f * sc;
            const f32 zbtn_w = 20.0f * sc;
            const f32 zpct_w = 42.0f * sc;
            const f32 ur_w = 38.0f * sc;
            f32 rrx = px + pw - 6.0f * sc;

            rrx -= save_w;
            const std::string save_lbl = game_ui_studio_.layout_dirty ? "Save *" : "Save";
            if (uictx.button_at(rrx, cby, save_w, cbh, save_lbl,
                                game_ui_studio_.layout_dirty, game_ui_studio_.layout_dirty ? col_amb : col_grn, 8.8f,
                                "Save widget positions, sizes & anchors directly to .nui.json (no HTML re-bake!)")) {
                game_ui_studio_.req.save_layout = true;
            }
            rrx -= 5.0f * sc;

            // Zoom Controls: [ - ] [ 100% ] [ + ]
            rrx -= zbtn_w;
            if (uictx.button_at(rrx, cby, zbtn_w, cbh, "+", false, col_cyn, 9.6f, "Zoom In Canvas (Wheel Up / Ctrl+=)")) {
                game_ui_studio_.canvas_zoom = std::clamp(game_ui_studio_.canvas_zoom * 1.20f, 0.35f, 3.0f);
            }
            rrx -= (zpct_w + 2.0f * sc);
            const std::string zlbl = std::format("{:.0f}%", game_ui_studio_.canvas_zoom * 100.0f);
            if (uictx.button_at(rrx, cby, zpct_w, cbh, zlbl, std::abs(game_ui_studio_.canvas_zoom - 1.0f) > 0.02f,
                                col_mut, 8.6f, "Reset Canvas Zoom to 100% Fit & Center (Ctrl+0)")) {
                game_ui_studio_.canvas_zoom = 1.0f;
                game_ui_studio_.canvas_pan = {0.0f, 0.0f};
            }
            rrx -= (zbtn_w + 2.0f * sc);
            if (uictx.button_at(rrx, cby, zbtn_w, cbh, "-", false, col_cyn, 9.6f, "Zoom Out Canvas (Wheel Down / Ctrl+-)")) {
                game_ui_studio_.canvas_zoom = std::clamp(game_ui_studio_.canvas_zoom / 1.20f, 0.35f, 3.0f);
            }
            rrx -= 6.0f * sc;

            // Undo / Redo buttons right in Canvas Toolbar!
            rrx -= ur_w;
            if (uictx.button_at(rrx, cby, ur_w, cbh, "Redo", game_ui_studio_.can_redo_layout, col_cyn, 8.4f,
                                "Redo layout edit (Ctrl+Y / Ctrl+Shift+Z)")) {
                game_ui_studio_.req.redo_layout = true;
            }
            rrx -= (ur_w + 2.0f * sc);
            if (uictx.button_at(rrx, cby, ur_w, cbh, "Undo", game_ui_studio_.can_undo_layout, col_amb, 8.4f,
                                "Undo layout edit (Ctrl+Z)")) {
                game_ui_studio_.req.undo_layout = true;
            }

            // Left-side Quick-Add widgets (fit cleanly in remaining space)
            const f32 add_avail = std::max(0.0f, rrx - cbx - 6.0f * sc);
            if (add_avail >= 160.0f * sc) {
                const f32 add_w = std::clamp((add_avail - 9.0f * sc) * 0.25f, 38.0f * sc, 68.0f * sc);
                if (uictx.button_at(cbx, cby, add_w, cbh, "+Radial", false, col_cyn, 8.4f,
                                    "Add a live circular RadialBar (pawn.stamina01)")) {
                    game_ui_studio_.edit_layout_mode = true;
                    game_ui_studio_.req.add_radial_bar = true;
                }
                cbx += add_w + 3.0f * sc;
                if (uictx.button_at(cbx, cby, add_w, cbh, "+Input", false, col_acc, 8.4f,
                                    "Add an interactive TextInput box (player.name)")) {
                    game_ui_studio_.edit_layout_mode = true;
                    game_ui_studio_.req.add_text_input = true;
                }
                cbx += add_w + 3.0f * sc;
                if (uictx.button_at(cbx, cby, add_w, cbh, "+Grid", false, col_amb, 8.4f,
                                    "Add a scrollable Inventory Grid (drag-swap & tooltips)")) {
                    game_ui_studio_.edit_layout_mode = true;
                    game_ui_studio_.req.add_grid_inventory = true;
                }
                cbx += add_w + 3.0f * sc;
                if (uictx.button_at(cbx, cby, add_w, cbh, "+Radar", false, col_grn, 8.4f,
                                    "Add a live rotating Tactical Radar Minimap")) {
                    game_ui_studio_.edit_layout_mode = true;
                    game_ui_studio_.req.add_minimap = true;
                }
            }

            // Isolated Canvas Viewport Clip Opening (artboard zooms & pans STRICTLY inside this opening!)
            const f32 clip_x = px + 4.0f;
            const f32 clip_y = py + cth + 4.0f;
            const f32 clip_w = std::max(64.0f, pw - 8.0f);
            const f32 clip_h = std::max(48.0f, ph - cth - 22.0f * sc);

            const f32 pad = 12.0f * sc;
            const f32 avail_w = std::max(48.0f, clip_w - pad * 2.0f);
            const f32 avail_h = std::max(36.0f, clip_h - pad * 2.0f);
            constexpr f32 kAspect = 16.0f / 9.0f;
            f32 base_w = avail_w;
            f32 base_h = base_w / kAspect;
            if (base_h > avail_h) {
                base_h = avail_h;
                base_w = base_h * kAspect;
            }

            // Interactive Canvas Zoom (Mouse Wheel anchored at cursor + Ctrl +/-/0) & Pan (MMB / RMB / Space+LMB)
            const f32 mx_c = input.mouse_x();
            const f32 my_c = input.mouse_y();
            const bool over_canvas = (mx_c >= clip_x && mx_c <= clip_x + clip_w &&
                                      my_c >= clip_y && my_c <= clip_y + clip_h);
            const bool ctrl_c = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
            if (over_canvas && focused_text_id == 0) {
                const f32 wh = input.wheel_delta();
                if (std::abs(wh) > 0.01f) {
                    const f32 old_z = game_ui_studio_.canvas_zoom;
                    const f32 fac = (wh > 0.0f) ? 1.15f : (1.0f / 1.15f);
                    const f32 new_z = std::clamp(old_z * fac, 0.35f, 3.0f);
                    if (std::abs(new_z - old_z) > 1e-4f) {
                        const f32 cx_mid = clip_x + clip_w * 0.5f;
                        const f32 cy_mid = clip_y + clip_h * 0.5f;
                        const f32 rel_x = mx_c - (cx_mid + game_ui_studio_.canvas_pan.x);
                        const f32 rel_y = my_c - (cy_mid + game_ui_studio_.canvas_pan.y);
                        const f32 ratio = new_z / old_z;
                        game_ui_studio_.canvas_pan.x += rel_x * (1.0f - ratio);
                        game_ui_studio_.canvas_pan.y += rel_y * (1.0f - ratio);
                        game_ui_studio_.canvas_zoom = new_z;
                    }
                }
                if (ctrl_c && input.was_pressed(platform::Key::Equal)) {
                    game_ui_studio_.canvas_zoom = std::clamp(game_ui_studio_.canvas_zoom * 1.20f, 0.35f, 3.0f);
                } else if (ctrl_c && input.was_pressed(platform::Key::Minus)) {
                    game_ui_studio_.canvas_zoom = std::clamp(game_ui_studio_.canvas_zoom / 1.20f, 0.35f, 3.0f);
                } else if (ctrl_c && input.was_pressed(platform::Key::Num0)) {
                    game_ui_studio_.canvas_zoom = 1.0f;
                    game_ui_studio_.canvas_pan = {0.0f, 0.0f};
                }
                if (test_mode && input.was_pressed(platform::Key::Escape)) {
                    game_ui_studio_.edit_layout_mode = true;
                }
            }
            const bool pan_btn_down = input.is_down(platform::MouseButton::Middle) ||
                                      input.is_down(platform::MouseButton::Right) ||
                                      (input.is_down(platform::Key::Space) && input.is_down(platform::MouseButton::Left));
            const bool pan_btn_press = input.was_pressed(platform::MouseButton::Middle) ||
                                       input.was_pressed(platform::MouseButton::Right) ||
                                       (input.is_down(platform::Key::Space) && input.was_pressed(platform::MouseButton::Left));
            if (over_canvas && pan_btn_press) {
                game_ui_studio_.canvas_panning = true;
                game_ui_studio_.canvas_pan_anchor = {mx_c - game_ui_studio_.canvas_pan.x, my_c - game_ui_studio_.canvas_pan.y};
            }
            if (!pan_btn_down) game_ui_studio_.canvas_panning = false;
            if (game_ui_studio_.canvas_panning) {
                game_ui_studio_.canvas_pan = {mx_c - game_ui_studio_.canvas_pan_anchor.x,
                                              my_c - game_ui_studio_.canvas_pan_anchor.y};
                desired_cursor = platform::CursorShape::Move;
            }
            // Soft pan clamp so the artboard can never be lost off-screen
            const f32 max_px = base_w * game_ui_studio_.canvas_zoom * 0.75f + clip_w * 0.35f;
            const f32 max_py = base_h * game_ui_studio_.canvas_zoom * 0.75f + clip_h * 0.35f;
            game_ui_studio_.canvas_pan.x = std::clamp(game_ui_studio_.canvas_pan.x, -max_px, max_px);
            game_ui_studio_.canvas_pan.y = std::clamp(game_ui_studio_.canvas_pan.y, -max_py, max_py);

            const f32 cv_w = std::floor(base_w * game_ui_studio_.canvas_zoom + 0.5f);
            const f32 cv_h = std::floor(base_h * game_ui_studio_.canvas_zoom + 0.5f);
            const f32 cv_x = std::floor(clip_x + (clip_w - cv_w) * 0.5f + game_ui_studio_.canvas_pan.x + 0.5f);
            const f32 cv_y = std::floor(clip_y + (clip_h - cv_h) * 0.5f + game_ui_studio_.canvas_pan.y + 0.5f);

            // Draw Artboard clipped strictly inside Canvas viewport opening
            ui.push_clip(clip_x, clip_y, clip_w, clip_h);
            if (test_mode) {
                // Cinematic Frosted Isolation Backdrop in Mode: Test (soft ambient theater vignette + deep elevation shadow!)
                ui.rect_gradient(clip_x, clip_y, clip_w, clip_h,
                                 Vec4{0.016f, 0.022f, 0.034f, 0.96f},
                                 Vec4{0.008f, 0.012f, 0.020f, 0.98f});
                ui.rect_shadow(cv_x, cv_y, cv_w, cv_h, 6.0f, 28.0f * sc, Vec4{0.0f, 0.0f, 0.0f, 0.72f});
                // Frosted isolated stage inside artboard (subtle layered glass gradient mimicking blurred backdrop)
                ui.rect_rounded(cv_x - 1.5f, cv_y - 1.5f, cv_w + 3.0f, cv_h + 3.0f, 4.0f,
                                Vec4{0.040f, 0.052f, 0.072f, 1.0f}, Vec4{0.26f, 0.88f, 0.56f, 0.75f}, 1.5f);
                ui.rect_gradient(cv_x, cv_y, cv_w, cv_h,
                                 Vec4{0.072f, 0.095f, 0.132f, 0.92f},
                                 Vec4{0.028f, 0.038f, 0.056f, 0.96f});
                ui.rect_gradient_h(cv_x, cv_y, cv_w, cv_h,
                                   Vec4{0.015f, 0.020f, 0.030f, 0.35f},
                                   Vec4{0.10f, 0.14f, 0.20f, 0.18f});
            } else {
                ui.rect_rounded(cv_x - 1.5f, cv_y - 1.5f, cv_w + 3.0f, cv_h + 3.0f, 3.0f,
                                Vec4{0.055f, 0.068f, 0.090f, 1.0f}, Vec4{0.22f, 0.86f, 0.96f, 0.65f}, 1.5f);
                ui.rect_gradient(cv_x, cv_y, cv_w, cv_h,
                                 Vec4{0.064f, 0.082f, 0.112f, 1.0f},
                                 Vec4{0.036f, 0.046f, 0.064f, 1.0f});
                if (game_ui_studio_.canvas_show_grid) {
                    const Vec4 grid_minor{0.50f, 0.68f, 0.90f, 0.075f};
                    const Vec4 grid_mid{0.22f, 0.86f, 0.96f, 0.14f};
                    for (int i = 1; i < 16; ++i) {
                        const f32 lx = cv_x + (cv_w * static_cast<f32>(i)) / 16.0f;
                        ui.line(lx, cv_y, lx, cv_y + cv_h, 1.0f, (i == 8) ? grid_mid : grid_minor);
                    }
                    for (int j = 1; j < 9; ++j) {
                        const f32 ly = cv_y + (cv_h * static_cast<f32>(j)) / 9.0f;
                        ui.line(cv_x, ly, cv_x + cv_w, ly, 1.0f, grid_minor);
                    }
                    // 90% TV/HUD Safe-Zone rectangle
                    ui.rect_outline(cv_x + cv_w * 0.05f, cv_y + cv_h * 0.05f, cv_w * 0.90f, cv_h * 0.90f,
                                    1.0f, Vec4{0.96f, 0.78f, 0.30f, 0.16f});
                }
            }
            ui.pop_clip();

            // Canvas status footer below opening (zero overlap with widgets!)
            const std::string cfoot = std::format(
                "CANVAS 1920x1080  |  Zoom {:.0f}% (Wheel/RMB Pan)  |  Undo {} / Redo {}  |  {}",
                game_ui_studio_.canvas_zoom * 100.0f,
                game_ui_studio_.undo_count, game_ui_studio_.redo_count,
                test_mode ? "TEST ISOLATION (Blur Backdrop | ESC -> Edit)"
                          : "EDIT MODE (Drag / 8-Resize / Ctrl+Z / Ctrl+Y / Del)");
            ui.text(clip_x + 4.0f * sc, clip_y + clip_h + 3.0f * sc,
                    renderer::ui_fit_label(ui, cfoot, 8.6f * sc, clip_w - 8.0f * sc),
                    8.6f * sc, test_mode ? col_grn : col_mut);

            // Expose both Zoomed Artboard rect AND strict Clip Opening to frame_render_dual.inl!
            game_ui_studio_.canvas_rect = {cv_x, cv_y, cv_w, cv_h};
            game_ui_studio_.canvas_clip_rect = {clip_x, clip_y, clip_w, clip_h};
            game_ui_studio_.canvas_visible = true;
        };

        auto draw_inspector_content = [&](f32 rx, f32 ry, f32 rw, f32 max_y) {
            ui.text(rx, ry, "SELECTED WIDGET & ANCHOR", 9.4f * sc, col_cyn);
            ry += 15.0f * sc;

            // Widget cycle + Undo + Delete row
            const f32 nav_w = 22.0f * sc;
            if (uictx.button_at(rx, ry, nav_w, 21.0f * sc, "<", false, col_mut, 9.4f, "Select previous UI widget")) {
                game_ui_studio_.edit_layout_mode = true;
                game_ui_studio_.req.select_widget_delta = true;
                game_ui_studio_.req.select_delta = -1;
            }
            if (uictx.button_at(rx + nav_w + 3.0f * sc, ry, nav_w, 21.0f * sc, ">", false, col_mut, 9.4f, "Select next UI widget")) {
                game_ui_studio_.edit_layout_mode = true;
                game_ui_studio_.req.select_widget_delta = true;
                game_ui_studio_.req.select_delta = +1;
            }
            const f32 undo_w = 34.0f * sc;
            const f32 redo_w = 34.0f * sc;
            const f32 del_w = 28.0f * sc;
            const f32 info_x = rx + nav_w * 2.0f + 5.0f * sc;
            const f32 info_w = std::max(32.0f * sc, rw - (nav_w * 2.0f + 13.0f * sc + undo_w + redo_w + del_w));
            const std::string sel_txt = (game_ui_studio_.selected_widget_idx >= 0)
                ? std::format("#{} {} [{}]", game_ui_studio_.selected_widget_idx,
                              game_ui_studio_.selected_widget_id.empty() ? "widget" : game_ui_studio_.selected_widget_id,
                              game_ui_studio_.selected_widget_kind)
                : "Click widget on Canvas...";
            ui.rect_rounded(info_x, ry, info_w, 21.0f * sc, 4.0f * sc, col_card, col_bdr, 1.0f * sc);
            ui.text(info_x + 5.0f * sc, ry + 4.5f * sc,
                    renderer::ui_fit_label(ui, sel_txt, 8.8f * sc, info_w - 8.0f * sc),
                    8.8f * sc, game_ui_studio_.selected_widget_idx >= 0 ? col_cyn : col_mut);
            if (uictx.button_at(info_x + info_w + 3.0f * sc, ry, undo_w, 21.0f * sc, "Undo",
                                game_ui_studio_.can_undo_layout, col_amb, 8.2f, "Undo last layout edit (Ctrl+Z)")) {
                game_ui_studio_.req.undo_layout = true;
            }
            if (uictx.button_at(info_x + info_w + undo_w + 5.0f * sc, ry, redo_w, 21.0f * sc, "Redo",
                                game_ui_studio_.can_redo_layout, col_cyn, 8.2f, "Redo layout edit (Ctrl+Y / Ctrl+Shift+Z)")) {
                game_ui_studio_.req.redo_layout = true;
            }
            if (uictx.button_at(info_x + info_w + undo_w + redo_w + 7.0f * sc, ry, del_w, 21.0f * sc, "Del",
                                false, col_dng, 8.2f, "Remove selected widget (Delete)")) {
                if (game_ui_studio_.selected_widget_idx >= 0) game_ui_studio_.req.delete_selected_widget = true;
            }
            ry += 26.0f * sc;

            if (game_ui_studio_.selected_widget_idx >= 0 && ry + 76.0f * sc <= max_y) {
                f32 ex = game_ui_studio_.sel_x;
                f32 ey = game_ui_studio_.sel_y;
                f32 ew = game_ui_studio_.sel_w;
                f32 eh = game_ui_studio_.sel_h;
                f32 efs = game_ui_studio_.sel_font_size;
                f32 eax = game_ui_studio_.sel_anchor_x;
                f32 eay = game_ui_studio_.sel_anchor_y;
                bool edited_prop = false;

                const f32 anc_box_w = 68.0f * sc;
                const f32 num_area_w = std::max(90.0f * sc, rw - anc_box_w - 6.0f * sc);
                const f32 nw2 = (num_area_w - 4.0f * sc) * 0.5f;
                const f32 nh = 20.0f * sc;
                edited_prop |= uictx.numeric_field(9730u, rx, ry, nw2, nh, "X", col_cyn, ex, -400.0f, 2400.0f, 1.0f, "%.0f",
                                                   input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_);
                edited_prop |= uictx.numeric_field(9731u, rx + nw2 + 4.0f * sc, ry, nw2, nh, "Y", col_cyn, ey, -400.0f, 1600.0f, 1.0f, "%.0f",
                                                   input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_);
                edited_prop |= uictx.numeric_field(9732u, rx, ry + nh + 3.0f * sc, nw2, nh, "W", col_grn, ew, 16.0f, 2200.0f, 1.0f, "%.0f",
                                                   input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_);
                edited_prop |= uictx.numeric_field(9733u, rx + nw2 + 4.0f * sc, ry + nh + 3.0f * sc, nw2, nh, "H", col_grn, eh, 12.0f, 1400.0f, 1.0f, "%.0f",
                                                   input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_);
                edited_prop |= uictx.numeric_field(9734u, rx, ry + (nh + 3.0f * sc) * 2.0f, num_area_w, nh, "Sz", col_amb, efs, 8.0f, 72.0f, 0.5f, "%.1f",
                                                   input, focused_text_id, num_edit_buf_, num_edit_id_, ui_time_sec_);

                const f32 ax0 = rx + num_area_w + 6.0f * sc;
                const f32 cell = (anc_box_w - 4.0f * sc) / 3.0f;
                const f32 vals[3] = {0.0f, 0.5f, 1.0f};
                const char* anames[9] = {"TL", "TC", "TR", "ML", "MC", "MR", "BL", "BC", "BR"};
                for (int gy = 0; gy < 3; ++gy) {
                    for (int gx = 0; gx < 3; ++gx) {
                        const bool cur_a = (std::abs(eax - vals[gx]) < 0.1f && std::abs(eay - vals[gy]) < 0.1f);
                        if (uictx.button_at(ax0 + static_cast<f32>(gx) * (cell + 2.0f * sc),
                                            ry + static_cast<f32>(gy) * (nh + 3.0f * sc),
                                            cell, nh, anames[gy * 3 + gx], cur_a, col_amb, 8.0f,
                                            "Pin widget anchor to this screen edge/corner")) {
                            eax = vals[gx];
                            eay = vals[gy];
                            edited_prop = true;
                        }
                    }
                }
                if (edited_prop) {
                    game_ui_studio_.req.apply_widget_props = true;
                    game_ui_studio_.req.edit_x = ex;
                    game_ui_studio_.req.edit_y = ey;
                    game_ui_studio_.req.edit_w = ew;
                    game_ui_studio_.req.edit_h = eh;
                    game_ui_studio_.req.edit_anchor_x = eax;
                    game_ui_studio_.req.edit_anchor_y = eay;
                    game_ui_studio_.req.edit_font_size = efs;
                }
                ry += (nh + 3.0f * sc) * 3.0f + 10.0f * sc;
            } else {
                ui.rect_rounded(rx, ry, rw, 54.0f * sc, 5.0f * sc, col_card, col_bdr, 1.0f * sc);
                ui.text(rx + 8.0f * sc, ry + 8.0f * sc, "Tip: Click any widget on the Canvas", 9.4f * sc, col_txt);
                ui.text(rx + 8.0f * sc, ry + 24.0f * sc, "Drag to move, pull 8 handles to resize,", 8.8f * sc, col_mut);
                ui.text(rx + 8.0f * sc, ry + 37.0f * sc, "or use < > above to cycle widgets.", 8.8f * sc, col_mut);
                ry += 62.0f * sc;
            }

            // Quick Live HUD & Panel actions right inside Inspector for fast iteration
            if (ry + 68.0f * sc <= max_y) {
                ui.text(rx, ry, "QUICK HUD & PANEL PREVIEW", 9.4f * sc, col_grn);
                ry += 15.0f * sc;
                const f32 rbw2 = (rw - 5.0f * sc) * 0.5f;
                if (uictx.button_at(rx, ry, rbw2, 22.0f * sc, "Damage -20 HP", false, col_dng, 9.2f,
                                    "Test Health Bar + Crimson Damage Vignette + Shake Juice")) {
                    pawn_sys_.state.health = std::max(0.0f, pawn_sys_.state.health - 20.0f);
                }
                if (uictx.button_at(rx + rbw2 + 5.0f * sc, ry, rbw2, 22.0f * sc, "Heal 100%", false, col_grn, 9.2f)) {
                    pawn_sys_.state.health = pawn_sys_.state.max_health;
                }
                ry += 25.0f * sc;
                if (uictx.button_at(rx, ry, rbw2, 22.0f * sc, "Toggle 'pause'", false, col_acc, 9.2f)) {
                    game_ui_studio_.req.toggle_panel_req = true;
                    game_ui_studio_.req.panel_name = "pause";
                }
                if (uictx.button_at(rx + rbw2 + 5.0f * sc, ry, rbw2, 22.0f * sc, "Toggle 'mission'", false, col_amb, 9.2f)) {
                    game_ui_studio_.req.toggle_panel_req = true;
                    game_ui_studio_.req.panel_name = "mission_complete";
                }
                ry += 28.0f * sc;
            }
            if (ry + 28.0f * sc <= max_y) {
                if (uictx.button_at(rx, ry, rw, 23.0f * sc, "Test Arabic RTL Toast", false, col_cyn, 9.4f,
                                    "Preview connected Arabic RTL + mixed LTR numbers live on the Canvas")) {
                    game_ui_studio_.req.push_notif = true;
                    game_ui_studio_.req.notif_title = "تم اكتشاف المعبد المصري";
                    game_ui_studio_.req.notif_sub = "+250 XP  |  انتقال سريع مفتوح";
                    game_ui_studio_.req.notif_channel = "toast";
                    game_ui_studio_.req.notif_icon = game_ui_studio_.dynamic_icon_path;
                    game_ui_studio_.req.notif_accent = col_cyn;
                    game_ui_studio_.req.notif_duration = 4.5f;
                }
            }
        };

        auto draw_tester_content = [&](f32 rx, f32 ry, f32 rw, f32 max_y) {
            const f32 rbw2 = (rw - 5.0f * sc) * 0.5f;
            ui.text(rx, ry, "WORLD NOTIFICATIONS (data-nova-notify)", 9.2f * sc, col_amb);
            ry += 15.0f * sc;
            (void)uictx.text_input_box(9721u, rx, ry, rw, 22.0f * sc,
                                       game_ui_studio_.notif_title, "Notification Title...", input, focused_text_id,
                                       true, nullptr, ui_time_sec_);
            ry += 25.0f * sc;
            (void)uictx.text_input_box(9722u, rx, ry, rw, 22.0f * sc,
                                       game_ui_studio_.notif_sub, "Subtitle / Reward...", input, focused_text_id,
                                       true, nullptr, ui_time_sec_);
            ry += 26.0f * sc;

            if (uictx.button_at(rx, ry, rbw2, 22.0f * sc,
                                game_ui_studio_.notif_channel_idx == 0 ? "Ch: toast" : "Ch: killfeed",
                                false, col_cyn, 9.2f)) {
                game_ui_studio_.notif_channel_idx = 1 - game_ui_studio_.notif_channel_idx;
            }
            if (uictx.button_at(rx + rbw2 + 5.0f * sc, ry, rbw2, 22.0f * sc, "Send Toast", true, col_amb, 9.4f)) {
                game_ui_studio_.req.push_notif = true;
                game_ui_studio_.req.notif_title = game_ui_studio_.notif_title;
                game_ui_studio_.req.notif_sub = game_ui_studio_.notif_sub;
                game_ui_studio_.req.notif_channel = (game_ui_studio_.notif_channel_idx == 0) ? "toast" : "killfeed";
                game_ui_studio_.req.notif_icon = game_ui_studio_.dynamic_icon_path;
                game_ui_studio_.req.notif_accent = (game_ui_studio_.notif_channel_idx == 0) ? col_amb : col_cyn;
                game_ui_studio_.req.notif_duration = 4.0f;
            }
            ry += 26.0f * sc;

            const f32 rbw4 = (rw - 9.0f * sc) / 4.0f;
            if (uictx.button_at(rx, ry, rbw4, 21.0f * sc, "Achieve", false, col_grn, 8.6f)) {
                game_ui_studio_.req.push_notif = true;
                game_ui_studio_.req.notif_title = "ACHIEVEMENT UNLOCKED";
                game_ui_studio_.req.notif_sub = "Ace Pilot  |  +500 XP";
                game_ui_studio_.req.notif_channel = "toast";
                game_ui_studio_.req.notif_icon = game_ui_studio_.dynamic_icon_path;
                game_ui_studio_.req.notif_accent = col_grn;
                game_ui_studio_.req.notif_duration = 4.2f;
            }
            if (uictx.button_at(rx + (rbw4 + 3.0f * sc), ry, rbw4, 21.0f * sc, "Kill", false, col_dng, 8.6f)) {
                game_ui_studio_.req.push_notif = true;
                game_ui_studio_.req.notif_title = "Player [AK-74M] Enemy_01";
                game_ui_studio_.req.notif_sub = "";
                game_ui_studio_.req.notif_channel = "killfeed";
                game_ui_studio_.req.notif_icon.clear();
                game_ui_studio_.req.notif_accent = col_dng;
                game_ui_studio_.req.notif_duration = 3.5f;
            }
            if (uictx.button_at(rx + (rbw4 + 3.0f * sc) * 2.0f, ry, rbw4, 21.0f * sc, "Arabic", false, col_cyn, 8.6f,
                                "Test native connected Arabic RTL shaping + mixed LTR numbers")) {
                game_ui_studio_.req.push_notif = true;
                game_ui_studio_.req.notif_title = "تم اكتشاف المعبد المصري";
                game_ui_studio_.req.notif_sub = "+250 XP  |  انتقال سريع مفتوح";
                game_ui_studio_.req.notif_channel = "toast";
                game_ui_studio_.req.notif_icon = game_ui_studio_.dynamic_icon_path;
                game_ui_studio_.req.notif_accent = col_cyn;
                game_ui_studio_.req.notif_duration = 4.5f;
            }
            if (uictx.button_at(rx + (rbw4 + 3.0f * sc) * 3.0f, ry, rbw4, 21.0f * sc, "Clear", false, col_mut, 8.6f)) {
                game_ui_studio_.req.clear_notifs = true;
            }
            ry += 28.0f * sc;

            if (ry + 68.0f * sc <= max_y) {
                ui.text(rx, ry, std::format("3D WORLD MARKERS ({} pinned)", game_ui_studio_.world_pins.size()), 9.2f * sc, col_cyn);
                ry += 15.0f * sc;
                auto pin_on_selected = [&](const char* tpl, const char* title, f32 prog, Vec4 acc, bool clamp) {
                    GameUiWorldPin pin{};
                    pin.entity_idx = (selected >= 0 && selected < static_cast<int>(entities.size())) ? selected : -1;
                    if (pin.entity_idx >= 0) {
                        const auto& e = entities[static_cast<usize>(pin.entity_idx)];
                        pin.id = std::string(tpl) + "_" + std::to_string(pin.entity_idx);
                        pin.fallback_pos = e.world_center();
                        pin.offset_y = std::max(0.8f, e.half_extents.y * e.scale.y + 0.6f);
                        pin.title = std::string(title) + " " + e.name;
                    } else {
                        pin.id = std::string(tpl) + "_origin";
                        pin.fallback_pos = {0.0f, 1.8f, 0.0f};
                        pin.offset_y = 0.0f;
                        pin.title = title;
                    }
                    pin.template_name = tpl;
                    pin.progress01 = prog;
                    pin.icon_path = game_ui_studio_.dynamic_icon_path;
                    pin.accent = acc;
                    pin.clamp_to_edge = clamp;
                    bool updated = false;
                    for (auto& existing : game_ui_studio_.world_pins) {
                        if (existing.id == pin.id) { existing = pin; updated = true; break; }
                    }
                    if (!updated) game_ui_studio_.world_pins.push_back(std::move(pin));
                    toast("Pinned 3D World Marker (" + std::string(tpl) + ")!");
                };
                if (uictx.button_at(rx, ry, rbw2, 22.0f * sc, "+ [E] Interact", false, col_cyn, 9.0f)) {
                    pin_on_selected("interact", "[E]", -1.0f, col_cyn, false);
                }
                if (uictx.button_at(rx + rbw2 + 5.0f * sc, ry, rbw2, 22.0f * sc, "+ Enemy HP", false, col_dng, 9.0f)) {
                    pin_on_selected("enemy_hp", "TARGET", 0.65f, col_dng, false);
                }
                ry += 25.0f * sc;
                if (uictx.button_at(rx, ry, rbw2, 21.0f * sc, "+ Waypoint", false, col_amb, 9.0f)) {
                    pin_on_selected("interact", "OBJECTIVE", -1.0f, col_amb, true);
                }
                if (uictx.button_at(rx + rbw2 + 5.0f * sc, ry, rbw2, 21.0f * sc, "Clear Pins", false, col_mut, 9.0f)) {
                    game_ui_studio_.world_pins.clear();
                    game_ui_studio_.req.clear_markers = true;
                }
            }
        };

        // ---- 2. Adaptive Workspace Layout: Wide 3-Pane (Library | Real Canvas | Inspector/Tester) OR Compact Split ----
        const f32 body_y = cy + bar_h + 6.0f * sc;
        const f32 body_h = std::max(210.0f * sc, ch - bar_h - 8.0f * sc);

        if (cw >= 760.0f * sc) {
            const f32 left_w = std::clamp(cw * 0.21f, 195.0f * sc, 255.0f * sc);
            const f32 right_w = std::clamp(cw * 0.25f, 230.0f * sc, 295.0f * sc);
            const f32 center_x = cx + left_w + 6.0f * sc;
            const f32 center_w = std::max(260.0f * sc, cw - left_w - right_w - 12.0f * sc);
            const f32 right_x = center_x + center_w + 6.0f * sc;

            draw_library_pane(cx, body_y, left_w, body_h);
            draw_canvas_pane(center_x, body_y, center_w, body_h);

            // Right Pane with clean [Inspector] / [Live Tester] tabs
            ui.rect_rounded(right_x, body_y, right_w, body_h, 6.0f * sc, col_bg, col_bdr, 1.0f * sc);
            ui.push_clip(right_x + 2.0f, body_y + 2.0f, right_w - 4.0f, body_h - 4.0f);
            const f32 rx = right_x + 8.0f * sc;
            const f32 rw = right_w - 16.0f * sc;
            f32 ry = body_y + 6.0f * sc;
            const f32 tw2 = (rw - 4.0f * sc) * 0.5f;
            if (uictx.button_at(rx, ry, tw2, 22.0f * sc, "Inspector", game_ui_studio_.right_panel_tab == 0, col_cyn, 9.6f)) {
                game_ui_studio_.right_panel_tab = 0;
            }
            if (uictx.button_at(rx + tw2 + 4.0f * sc, ry, tw2, 22.0f * sc, "Live Tester", game_ui_studio_.right_panel_tab == 1, col_amb, 9.6f)) {
                game_ui_studio_.right_panel_tab = 1;
            }
            ry += 28.0f * sc;
            if (game_ui_studio_.right_panel_tab == 0) {
                draw_inspector_content(rx, ry, rw, body_y + body_h - 6.0f * sc);
            } else {
                draw_tester_content(rx, ry, rw, body_y + body_h - 6.0f * sc);
            }
            ui.pop_clip();
        } else {
            // Compact Split-Window Layout: Top = Real 16:9 Canvas | Bottom = Tabbed [Inspector | Library | Tester]
            const f32 top_h = std::clamp(body_h * 0.50f, 160.0f * sc, body_h - 150.0f * sc);
            draw_canvas_pane(cx, body_y, cw, top_h);

            const f32 bot_y = body_y + top_h + 6.0f * sc;
            const f32 bot_h = std::max(140.0f * sc, body_h - top_h - 6.0f * sc);
            ui.rect_rounded(cx, bot_y, cw, bot_h, 6.0f * sc, col_bg, col_bdr, 1.0f * sc);
            ui.push_clip(cx + 2.0f, bot_y + 2.0f, cw - 4.0f, bot_h - 4.0f);
            const f32 bx0 = cx + 8.0f * sc;
            const f32 bw0 = cw - 16.0f * sc;
            const f32 tw3 = (bw0 - 8.0f * sc) / 3.0f;
            f32 by0 = bot_y + 6.0f * sc;
            if (uictx.button_at(bx0, by0, tw3, 21.0f * sc, "Inspector", game_ui_studio_.compact_bottom_tab == 0, col_cyn, 9.2f)) {
                game_ui_studio_.compact_bottom_tab = 0;
            }
            if (uictx.button_at(bx0 + tw3 + 4.0f * sc, by0, tw3, 21.0f * sc, "Library", game_ui_studio_.compact_bottom_tab == 1, col_acc, 9.2f)) {
                game_ui_studio_.compact_bottom_tab = 1;
            }
            if (uictx.button_at(bx0 + (tw3 + 4.0f * sc) * 2.0f, by0, tw3, 21.0f * sc, "Live Tester", game_ui_studio_.compact_bottom_tab == 2, col_amb, 9.2f)) {
                game_ui_studio_.compact_bottom_tab = 2;
            }
            by0 += 26.0f * sc;
            if (game_ui_studio_.compact_bottom_tab == 0) {
                draw_inspector_content(bx0, by0, bw0, bot_y + bot_h - 6.0f * sc);
            } else if (game_ui_studio_.compact_bottom_tab == 1) {
                ui.pop_clip();
                draw_library_pane(cx, by0, cw, std::max(80.0f * sc, bot_y + bot_h - by0));
                uictx.end_floating_window(win_game_ui_studio_);
                return;
            } else {
                draw_tester_content(bx0, by0, bw0, bot_y + bot_h - 6.0f * sc);
            }
            ui.pop_clip();
        }

        uictx.end_floating_window(win_game_ui_studio_);
    }
