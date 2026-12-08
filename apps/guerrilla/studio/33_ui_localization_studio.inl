    // =========================================================================
    // NOVA STUDIO 1.0 — PHASE I.4: LOCALIZATION STUDIO (.nova.loc.json)
    // Window ID 18 (Dockable Chrome Tab / Split View / Isolate / Floating)
    //   - Centralized String Table for HUD (data-nova-text="loc.<key>"),
    //     Actor Graph SetUiText ("@key"), Cutscene Subtitles ("@key"),
    //     and Lua scripts (nova.loc("key") / nova.set_locale("ar")).
    // =========================================================================

    struct LocalizationStudioState {
        gameplay::actor::LocalizationTable table{};
        std::filesystem::path file_path{};
        bool dirty = false;
        std::string search_filter{};
        std::string new_key{};
        std::string new_default_text{};
        std::string new_locale_code{};
    };

    LocalizationStudioState loc_studio_{};

    void sync_loc_to_hud_and_lua() {
        script_engine_.set_var("loc.locale", loc_studio_.table.active_locale);
        for (const auto& [k, _] : loc_studio_.table.entries) {
            script_engine_.set_var("loc." + k, loc_studio_.table.lookup(k));
        }
    }

    void set_active_locale(std::string_view code) {
        if (code.empty()) return;
        loc_studio_.table.set_locale(code);
        sync_loc_to_hud_and_lua();
        toast("Active Language -> " + loc_studio_.table.active_locale);
    }

    void open_localization_studio(bool dock_split = true) {
        win_localization_studio_.open = true;
        win_localization_studio_.minimized = false;
        win_localization_studio_.z_order = ++floating_z_counter_;
        if (dock_split) {
            dock_window_as_tab(18, true);
        }
        sync_loc_to_hud_and_lua();
    }

    void open_localization_file(const std::filesystem::path& abs_path) {
        gameplay::actor::LocalizationTable loaded{};
        std::string err;
        if (!gameplay::actor::load_loc_table(abs_path, loaded, &err)) {
            toast("Could not load localization table: " + err);
            return;
        }
        loc_studio_.table = std::move(loaded);
        loc_studio_.file_path = abs_path;
        loc_studio_.dirty = false;
        open_localization_studio(dock_split_mode_);
        toast("Loaded Localization Table -> " + abs_path.filename().string());
    }

    void draw_localization_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui,
                                         const platform::Input& input, f32 sc, bool focused, bool lmb_dbl) {
        using namespace gameplay::actor;
        const auto& theme = renderer::kNovaStudioTheme;
        const Vec4 col_bg = theme.well;
        const Vec4 col_card = theme.card;
        const Vec4 col_border = theme.border;
        const Vec4 col_text = theme.text;
        const Vec4 col_muted = theme.muted_text;
        const Vec4 col_accent = theme.accent;
        const Vec4 col_green = theme.positive;
        const Vec4 col_amber = theme.warning;
        const Vec4 col_danger = theme.danger;

        const std::string title = std::format("NOVA Localization Studio  [{}]{}",
                                              loc_studio_.table.active_locale, loc_studio_.dirty ? " *" : "");
        if (!uictx.begin_floating_window(win_localization_studio_, title, renderer::UiIcon::Layers, col_accent,
                                         floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }

        LocalizationTable& tbl = loc_studio_.table;
        const f32 cx = uictx.x;
        const f32 cw = uictx.w;
        bool changed = false;

        // ---- 1. Active Language Pills + Save / Load / Sync Bar ----
        {
            const f32 bh = 24.0f * sc;
            f32 lx = cx;
            for (const std::string& lc : tbl.locales) {
                const f32 pw = std::max(38.0f * sc, ui.measure_text(lc, 10.4f * sc) + 16.0f * sc);
                if (lx + pw > cx + cw - 170.0f * sc) break;
                const bool act = (tbl.active_locale == lc);
                if (uictx.button_at(lx, uictx.y, pw, bh, lc, act, col_accent, 10.2f)) {
                    set_active_locale(lc);
                }
                lx += pw + 4.0f * sc;
            }
            const f32 save_w = 84.0f * sc;
            const f32 sync_w = 78.0f * sc;
            if (uictx.button_at(cx + cw - save_w - sync_w - 4.0f * sc, uictx.y, sync_w, bh, "Sync HUD", false, col_green, 9.8f,
                                "Push active locale strings into HUD (data-nova-text='loc.<key>') & Lua")) {
                sync_loc_to_hud_and_lua();
                toast(std::format("Synced {} localized strings ({}) to HUD & Lua", tbl.entries.size(), tbl.active_locale));
            }
            if (uictx.button_at(cx + cw - save_w, uictx.y, save_w, bh, "Save .loc", loc_studio_.dirty, col_amber, 10.0f,
                                "Save to assets/localization/strings.nova.loc.json")) {
                const auto save_p = !loc_studio_.file_path.empty()
                    ? loc_studio_.file_path
                    : (asset_vfs_.root() / "localization" / "strings.nova.loc.json");
                std::string err;
                if (save_loc_table(save_p, tbl, &err)) {
                    loc_studio_.file_path = save_p;
                    loc_studio_.dirty = false;
                    sync_loc_to_hud_and_lua();
                    asset_vfs_.request_rescan();
                    toast("Saved Localization -> " + save_p.filename().string());
                } else {
                    toast("Save localization failed: " + err);
                }
            }
            uictx.y += bh + 6.0f * sc;
        }

        // Usage hint bar
        ui.text(cx + 2.0f * sc, uictx.y,
                "Use '@key' in Actor SetUiText / Cutscene Subtitles, 'data-nova-text=\"loc.key\"' in HTML HUD, or nova.loc(\"key\") in Lua.",
                9.2f * sc, col_muted);
        uictx.y += 16.0f * sc;

        // ---- 2. Add New Key + Add Custom Locale Row ----
        {
            const f32 bh = 22.0f * sc;
            const f32 kw = std::max(90.0f * sc, (cw - 196.0f * sc) * 0.42f);
            const f32 tw = std::max(100.0f * sc, (cw - 196.0f * sc) * 0.58f);
            (void)uictx.text_input_box(9780u, cx, uictx.y, kw, bh, loc_studio_.new_key, "new.key...",
                                       input, focused_text_id, false, nullptr, ui_time_sec_);
            (void)uictx.text_input_box(9781u, cx + kw + 4.0f * sc, uictx.y, tw, bh, loc_studio_.new_default_text,
                                       "Default text...", input, focused_text_id, false, nullptr, ui_time_sec_);
            if (uictx.button_at(cx + kw + tw + 8.0f * sc, uictx.y, 74.0f * sc, bh, "+ Add Key", true, col_green, 9.8f) &&
                !loc_studio_.new_key.empty()) {
                tbl.set_text(loc_studio_.new_key, tbl.active_locale, loc_studio_.new_default_text);
                if (tbl.active_locale != tbl.fallback_locale) {
                    tbl.set_text(loc_studio_.new_key, tbl.fallback_locale, loc_studio_.new_default_text);
                }
                loc_studio_.new_key.clear();
                loc_studio_.new_default_text.clear();
                changed = true;
            }
            (void)uictx.text_input_box(9782u, cx + cw - 106.0f * sc, uictx.y, 50.0f * sc, bh, loc_studio_.new_locale_code,
                                       "de..", input, focused_text_id, false, nullptr, ui_time_sec_);
            if (uictx.button_at(cx + cw - 52.0f * sc, uictx.y, 52.0f * sc, bh, "+ Lang", false, col_accent, 9.5f) &&
                !loc_studio_.new_locale_code.empty()) {
                tbl.set_locale(loc_studio_.new_locale_code);
                loc_studio_.new_locale_code.clear();
                changed = true;
            }
            uictx.y += bh + 6.0f * sc;
        }

        // ---- 3. Search Filter ----
        (void)uictx.text_input_box(9783u, cx, uictx.y, cw, 22.0f * sc, loc_studio_.search_filter,
                                   "Search keys or translations...", input, focused_text_id, true, nullptr, ui_time_sec_);
        uictx.y += 28.0f * sc;

        // ---- 4. Editable Key / Translation Table ----
        std::string q = loc_studio_.search_filter;
        for (char& c : q) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

        const f32 del_w = 24.0f * sc;
        const f32 key_col_w = std::clamp(cw * 0.26f, 100.0f * sc, 170.0f * sc);
        const f32 val_col_w = std::max(100.0f * sc, cw - key_col_w - del_w - 12.0f * sc);

        ui.text(cx + 4.0f * sc, uictx.y, "KEY", 9.4f * sc, col_muted);
        ui.text(cx + key_col_w + 8.0f * sc, uictx.y,
                std::format("TRANSLATION ({})", tbl.active_locale), 9.4f * sc, col_accent);
        uictx.y += 15.0f * sc;

        std::string key_to_delete;
        u32 row_idx = 0u;
        for (auto& [k, by_loc] : tbl.entries) {
            std::string& val = by_loc[tbl.active_locale];
            if (!q.empty()) {
                std::string hay = k + " " + val + " " + tbl.lookup_for(k, tbl.fallback_locale);
                for (char& c : hay) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (hay.find(q) == std::string::npos) { ++row_idx; continue; }
            }
            const f32 rh = 24.0f * sc;
            ui.rect_rounded(cx, uictx.y, key_col_w, rh - 2.0f * sc, 4.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.text(cx + 6.0f * sc, uictx.text_y(uictx.y, rh - 2.0f * sc, 9.8f * sc),
                    renderer::ui_fit_label(ui, k, 9.8f * sc, key_col_w - 10.0f * sc), 9.8f * sc, col_text);
            const std::string ph = (tbl.active_locale != tbl.fallback_locale)
                ? tbl.lookup_for(k, tbl.fallback_locale)
                : std::string("enter text...");
            if (uictx.text_input_box(9800u + row_idx, cx + key_col_w + 4.0f * sc, uictx.y, val_col_w, rh - 2.0f * sc,
                                     val, ph, input, focused_text_id, false, nullptr, ui_time_sec_)) {
                changed = true;
            }
            if (uictx.button_at(cx + cw - del_w, uictx.y, del_w, rh - 2.0f * sc, "x", false, col_danger, 9.6f, "Delete key")) {
                key_to_delete = k;
            }
            uictx.y += rh + 1.0f * sc;
            ++row_idx;
        }
        if (!key_to_delete.empty()) {
            tbl.remove_key(key_to_delete);
            changed = true;
        }
        if (changed) {
            loc_studio_.dirty = true;
            sync_loc_to_hud_and_lua();
        }

        uictx.end_floating_window(win_localization_studio_);
    }
