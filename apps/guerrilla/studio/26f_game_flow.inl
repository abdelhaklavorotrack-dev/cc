public:
    // ============================================================ PHASE H.1: GAME FLOW (pause, win / lose, lives,
    // checkpoints, level switching, save / load of the game state)
    // The rules live in nova::world::GameFlow (unit-tested); this is the Studio host that owns the scene:
    //   * Pause / Victory / Game Over freeze the gameplay clock (game_sim_dt) and show a built-in menu.
    //   * Graph commands SetCheckpoint / LoadLevel / WinGame / LoseGame / SaveGame / LoadGame.
    //   * Deaths cost a life; with lives left the player respawns at the last checkpoint.
    //   * LoadLevel in editor Play keeps the scene being edited: the Play-start scene is written to a temp
    //     file on the first switch and loaded back on Stop (the edited level file is never touched).

    enum class GameMenuAction : u8 { None, Quit, StopPlay, MainMenu };

    // Set by the app loop: the exported game has an HTML main menu ("Main Menu" button, main_menu command).
    bool game_has_main_menu = false;

    [[nodiscard]] bool game_frozen() const noexcept { return !editor_mode && game_flow_.frozen(); }
    [[nodiscard]] bool game_ended() const noexcept { return !editor_mode && game_flow_.ended(); }
    [[nodiscard]] bool game_paused() const noexcept { return !editor_mode && game_flow_.state() == nova::world::GameState::Paused; }
    // Gameplay time step: 0 while paused or after the game ended (UI keeps the real frame time).
    [[nodiscard]] f32 game_sim_dt(f32 frame_dt) const noexcept { return game_frozen() ? 0.0f : frame_dt; }
    [[nodiscard]] const nova::world::GameFlow& game_flow() const noexcept { return game_flow_; }
    [[nodiscard]] nova::world::GameRules& game_rules() noexcept { return game_flow_.rules; }

    bool game_pause() {
        if (editor_mode || !game_flow_.pause()) return false;
        play_mouse_captured = false;
        return true;
    }
    bool game_resume() {
        if (editor_mode || !game_flow_.resume()) return false;
        play_mouse_captured = true;
        return true;
    }
    bool game_toggle_pause() { return game_paused() ? game_resume() : game_pause(); }

    // Called by enter_play_mode: a new play-through of the scene in the editor (or the exported game's start scene).
    void game_flow_begin_play() {
        game_start_path_ = current_scene_path;
        game_level_path_ = current_scene_path;
        game_flow_.start(game_level_id(current_scene_path));
        game_pending_level_.clear();
        game_pending_restart_ = false;
        game_pending_apply_ = false;
        game_spawn_override_ = false;
        game_on_origin_level_ = true;
        game_origin_saved_ = false;
        game_pending_new_ = false;
        game_menu_page_ = 0;
        game_level_entry_vars_.clear();
        game_sync_audio();
        music_begin_play(); // Phase I.1: the level's music
    }

    // Called at the end of stop_play_mode: after a level switch the edited scene comes back from the temp file.
    void game_flow_end_play(renderer::WorldRenderer& world) {
        game_pending_level_.clear();
        game_pending_restart_ = false;
        game_pending_apply_ = false;
        game_spawn_override_ = false;
        game_pending_new_ = false;
        game_menu_page_ = 0;
        game_flow_.start(game_level_id(current_scene_path));
        game_sync_audio();
        music_end_play();
        if (!game_origin_saved_) return;
        game_origin_saved_ = false;
        const bool ok = load_scene_json(game_origin_temp_, world);
        current_scene_path = game_origin_path_;
        scene_dirty = game_origin_dirty_;
        selected = std::min(play_selected_snapshot_, static_cast<int>(entities.size()) - 1);
        multi_selected_ = play_multi_selected_snapshot_;
        actor_studio_.bound_entity_idx = play_bound_actor_snapshot_;
        std::error_code ec;
        std::filesystem::remove(game_origin_temp_, ec);
        toast(ok ? "Returned to NOVA Studio Editor (scene restored after the level switch)"
                 : "Could not reload the edited scene after the level switch - it was kept in " +
                       path_generic_utf8(game_origin_temp_));
    }

    // ---- Requests (run at the next safe point of the Play loop, never inside an event handler) ----------------
    void game_request_level(std::string_view level) {
        if (editor_mode || level.empty()) return;
        game_pending_level_ = std::string(level);
    }
    void game_request_restart() {
        if (editor_mode) return;
        if (game_flow_.ended()) game_flow_.retry();
        else (void)game_flow_.resume();
        game_pending_restart_ = true;
        play_mouse_captured = true;
    }
    // Victory / Game Over -> "Retry": back at the last checkpoint when the player lost, else the level restarts.
    void game_retry() {
        if (editor_mode) return;
        const bool lost = game_flow_.state() == nova::world::GameState::Lost;
        game_flow_.retry();
        play_mouse_captured = true;
        if (lost && game_flow_.checkpoint().valid) {
            game_respawn_at(game_flow_.checkpoint().pos, game_flow_.checkpoint().yaw);
        } else {
            game_pending_restart_ = true;
        }
    }
    void game_respawn_at_checkpoint() {
        if (editor_mode) return;
        if (!game_flow_.checkpoint().valid) {
            toast("No checkpoint yet");
            return;
        }
        (void)game_flow_.resume();
        play_mouse_captured = true;
        game_respawn_at(game_flow_.checkpoint().pos, game_flow_.checkpoint().yaw);
    }

    // The Play loop asks this right before the player spawns (Play start, respawn, level load).
    void game_apply_spawn_override(Vec3& io_feet, f32& io_yaw) {
        if (!game_spawn_override_) return;
        game_spawn_override_ = false;
        io_feet = game_spawn_feet_;
        io_yaw = game_spawn_yaw_;
    }

    // Per Play frame, before the player death tick and the actors.
    void tick_game_flow(f32 dt, renderer::WorldRenderer& world) {
        if (editor_mode) return;
        game_flow_.tick(dt);
        game_sync_audio();
        if (!game_flow_.frozen()) game_menu_page_ = 0;
        if (game_pending_new_) {
            // New Game: a fresh play-through from the scene Play started on, no variables carried.
            game_pending_new_ = false;
            game_pending_level_.clear();
            game_pending_restart_ = false;
            game_pending_apply_ = false;
            game_level_entry_vars_.clear();
            if (game_on_origin_level_) game_restart_level(world);
            else (void)game_switch_level(path_generic_utf8(game_start_path_), world, false);
            game_flow_.start(game_level_id(game_start_path_));
            play_mouse_captured = true;
        } else if (!game_pending_level_.empty()) {
            const std::string req = std::move(game_pending_level_);
            game_pending_level_.clear();
            game_pending_restart_ = false;
            // A loaded save brings its own variables: nothing is carried into it.
            if (!game_switch_level(req, world, game_flow_.rules.keep_vars_between_levels && !game_pending_apply_)) {
                game_pending_apply_ = false;
            }
        } else if (game_pending_restart_) {
            game_pending_restart_ = false;
            game_restart_level(world);
        }
        // A loaded save is applied once the level's graphs run and the player stands at the saved spot.
        if (game_pending_apply_ && play_graphs_spawned_ && !play_spawn_from_pawn_req) {
            game_pending_apply_ = false;
            game_apply_save(game_pending_save_);
        }
    }

    // ---- Graph commands: SetCheckpoint / LoadLevel / WinGame / LoseGame / SaveGame / LoadGame (any target) -------
    void execute_game_command(gameplay::actor::ActorCommand c, const nova::world::Event& ev) {
        using gameplay::actor::ActorCommand;
        if (editor_mode) return;
        switch (c) {
            case ActorCommand::SetCheckpoint: {
                Vec3 at = pawn_sys_.state.feet_pos;
                std::string name = "Player";
                if (!ev.tag.empty()) {
                    const int ni = find_entity_by_name(ev.tag);
                    if (ni < 0) {
                        toast(std::format("Set Checkpoint: no actor named '{}'", ev.tag));
                        return;
                    }
                    at = entities[static_cast<usize>(ni)].position;
                    name = entities[static_cast<usize>(ni)].name;
                } else if (const int si = find_entity_by_guid(ev.source); si >= 0) {
                    at = entities[static_cast<usize>(si)].position;
                    name = entities[static_cast<usize>(si)].name;
                }
                at.y = ground_height_at(at.x, at.z);
                const bool same = game_flow_.checkpoint().valid && game_flow_.checkpoint().name == name;
                game_flow_.set_checkpoint(name, at, pawn_sys_.state.look_yaw);
                if (!same) {
                    const bool saved = game_flow_.rules.autosave_at_checkpoint && game_save("auto", true);
                    toast("Checkpoint: " + name + (saved ? "  (saved)" : ""));
                }
                return;
            }
            case ActorCommand::LoadLevel:
                if (ev.tag.empty()) {
                    toast("Load Level: no scene given");
                    return;
                }
                game_request_level(ev.tag);
                return;
            case ActorCommand::WinGame:
                if (game_flow_.win(ev.tag.empty() ? std::string_view("Mission complete") : std::string_view(ev.tag))) {
                    play_mouse_captured = false;
                }
                return;
            case ActorCommand::LoseGame:
                if (game_flow_.lose(ev.tag.empty() ? std::string_view("Mission failed") : std::string_view(ev.tag))) {
                    play_mouse_captured = false;
                }
                return;
            case ActorCommand::SaveGame:
                (void)game_save(ev.tag);
                return;
            case ActorCommand::LoadGame:
                (void)game_load(ev.tag);
                return;
            default:
                return;
        }
    }

    // ---- Save / load ------------------------------------------------------------------------------------------
    [[nodiscard]] std::filesystem::path game_saves_dir() {
        ensure_vfs_initialized();
        const std::filesystem::path root = asset_vfs_.root();
        return root.empty() ? std::filesystem::path("Saves") : root / "Saves";
    }
    [[nodiscard]] std::filesystem::path game_save_path(std::string_view slot) {
        return game_saves_dir() / (nova::world::sanitize_save_slot(slot) + ".nova.game.json");
    }
    [[nodiscard]] bool game_save_exists(std::string_view slot) {
        return game_save_info(slot) != nullptr;
    }
    // The saves on disk, newest first (re-read at most once a second, and after every save).
    const std::vector<nova::world::GameSaveInfo>& game_saves(bool force = false) {
        const auto now = std::chrono::steady_clock::now();
        if (force || !game_saves_read_ || now - game_saves_t_ > std::chrono::seconds(1)) {
            game_saves_cache_ = nova::world::list_game_saves(game_saves_dir());
            game_saves_t_ = now;
            game_saves_read_ = true;
        }
        return game_saves_cache_;
    }
    [[nodiscard]] const nova::world::GameSaveInfo* game_save_info(std::string_view slot) {
        const std::string want = nova::world::sanitize_save_slot(slot);
        for (const auto& i : game_saves()) {
            if (i.slot == want) return &i;
        }
        return nullptr;
    }
    // "Level2  |  12:05  |  05 Dec 20:41" (level, play time, when it was saved in local time).
    [[nodiscard]] static std::string game_save_label(const nova::world::GameSaveInfo& i) {
        std::string lvl = std::filesystem::path(i.level).filename().string();
        for (std::string_view ext : {".nscene", ".json", ".nova"}) {
            if (lvl.size() > ext.size() && lvl.ends_with(ext)) lvl.resize(lvl.size() - ext.size());
        }
        std::string out = (lvl.empty() ? std::string("?") : lvl) + "  |  " + nova::world::format_play_time(i.play_time);
        if (i.saved_unix > 0) {
            const std::time_t t = static_cast<std::time_t>(i.saved_unix);
            std::tm tmv{};
#ifdef _WIN32
            const bool ok = localtime_s(&tmv, &t) == 0;
#else
            const bool ok = localtime_r(&t, &tmv) != nullptr;
#endif
            char buf[32] = {};
            if (ok && std::strftime(buf, sizeof(buf), "%d %b %H:%M", &tmv) > 0) out += std::string("  |  ") + buf;
        }
        return out;
    }

    // Continue: the newest save, whatever its slot.
    bool game_continue() {
        if (editor_mode) return false;
        const auto& list = game_saves(true);
        if (list.empty()) {
            toast("No saved game yet");
            return false;
        }
        return game_load(list.front().slot);
    }
    // New Game: start the play-through again from the first level (lives, clock, variables reset).
    void game_new_game() {
        if (editor_mode) return;
        game_pending_new_ = true;
        (void)game_flow_.resume();
        if (game_flow_.ended()) game_flow_.retry();
    }

    bool game_save(std::string_view slot, bool quiet = false) {
        if (editor_mode) return false;
        nova::world::GameSave s;
        game_flow_.fill_save(s);
        s.saved_unix = static_cast<i64>(std::time(nullptr));
        s.player_pos = pawn_sys_.state.feet_pos;
        s.player_yaw = pawn_sys_.state.look_yaw;
        s.player_health = pawn_sys_.state.health;
        for (const auto& [k, v] : actor_runtime_.vars()) s.vars[k] = v;
        s.destroyed.assign(destroyed_actor_guids_.begin(), destroyed_actor_guids_.end());
        std::sort(s.destroyed.begin(), s.destroyed.end());
        const std::filesystem::path p = game_save_path(slot);
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
        std::string err;
        if (!nova::core::write_file_atomic(p, nova::world::game_save_to_json(s), {}, &err)) {
            toast("Save failed: " + (err.empty() ? path_generic_utf8(p) : err));
            return false;
        }
        (void)game_saves(true);
        if (!quiet) toast("Game saved: " + nova::world::sanitize_save_slot(slot));
        return true;
    }

    bool game_load(std::string_view slot) {
        if (editor_mode) return false;
        const std::filesystem::path p = game_save_path(slot);
        std::ifstream f(p, std::ios::binary);
        if (!f) {
            toast("No save in slot '" + nova::world::sanitize_save_slot(slot) + "'");
            return false;
        }
        std::ostringstream ss;
        ss << f.rdbuf();
        nova::world::GameSave s;
        std::string err;
        if (!nova::world::game_save_from_json(ss.str(), s, &err)) {
            toast("Load failed: " + err);
            return false;
        }
        const std::filesystem::path lp = s.level.empty() ? game_level_path_ : game_resolve_level(s.level);
        if (lp.empty()) {
            toast("Load failed: level not found: " + s.level);
            return false;
        }
        (void)game_flow_.resume();
        if (game_flow_.ended()) game_flow_.retry();
        game_pending_save_ = std::move(s);
        game_pending_apply_ = true;
        if (game_same_path(lp, game_level_path_)) game_pending_restart_ = true;
        else game_pending_level_ = path_generic_utf8(lp);
        play_mouse_captured = true;
        return true;
    }

    // ---- HUD / HTML bindings: game.lives, game.time, game.state, game.checkpoint, game.deaths, game.level,
    //      game.message ---------------------------------------------------------------------------------------
    bool game_flow_ui_text(std::string_view id, std::string& out) {
        // save.<slot> (save.slot1, save.auto ...): "Level | time | date" or "Empty"; save.latest: the newest one.
        if (id.starts_with("save.")) {
            const std::string_view slot = id.substr(5);
            if (slot == "latest") {
                const auto& list = game_saves();
                out = list.empty() ? std::string("No saved game") : list.front().slot + ":  " + game_save_label(list.front());
            } else if (slot == "count") {
                out = std::format("{}", game_saves().size());
            } else {
                const auto* i = game_save_info(slot);
                out = i ? game_save_label(*i) : std::string("Empty");
            }
            return true;
        }
        if (!id.starts_with("game.")) return false;
        const std::string_view k = id.substr(5);
        if (k == "lives") {
            out = game_flow_.lives_limited() ? std::format("{}", game_flow_.lives_left()) : std::string("--");
        } else if (k == "time") {
            out = nova::world::format_play_time(game_flow_.play_time());
        } else if (k == "state") {
            out = nova::world::game_state_name(game_flow_.state());
        } else if (k == "checkpoint") {
            out = game_flow_.checkpoint().valid ? game_flow_.checkpoint().name : std::string("-");
        } else if (k == "deaths") {
            out = std::format("{}", game_flow_.deaths());
        } else if (k == "level") {
            out = std::filesystem::path(game_flow_.level()).stem().stem().string();
        } else if (k == "message") {
            out = game_flow_.message();
        } else {
            return false;
        }
        return true;
    }
    bool game_flow_ui_value(std::string_view id, f32& out) const {
        if (id == "game.lives") out = static_cast<f32>(game_flow_.lives_left());
        else if (id == "game.time") out = static_cast<f32>(game_flow_.play_time());
        else if (id == "game.deaths") out = static_cast<f32>(game_flow_.deaths());
        else if (id == "game.lives01") {
            out = game_flow_.lives_limited()
                      ? std::clamp(static_cast<f32>(game_flow_.lives_left()) / static_cast<f32>(game_flow_.rules.lives), 0.0f, 1.0f)
                      : 1.0f;
        } else return false;
        return true;
    }

    // ---- HTML menus: a HUD panel named "pause" / "victory" / "gameover" replaces the built-in menu ----------------
    [[nodiscard]] std::string_view game_flow_panel() const noexcept {
        if (!game_frozen()) return {};
        switch (game_flow_.state()) {
            case nova::world::GameState::Paused: return "pause";
            case nova::world::GameState::Won: return "victory";
            case nova::world::GameState::Lost: return "gameover";
            default: return {};
        }
    }
    // Opens the HUD panel of the current state and closes the others. True when the HUD draws this state's menu
    // (then the built-in menu is skipped and the HUD takes the clicks).
    template <class Hud>
    bool sync_game_flow_html_panels(Hud& hud) const {
        const std::string_view want = game_flow_panel();
        bool shown = false;
        for (std::string_view p : {std::string_view("pause"), std::string_view("victory"), std::string_view("gameover")}) {
            if (!hud.has_panel(p)) continue;
            const bool open = p == want;
            if (open != hud.is_panel_open(p)) {
                if (open) hud.open_panel(p);
                else hud.close_panel(p);
            }
            shown |= open;
        }
        hud.hud_interactive = shown;
        return shown;
    }

    // ---- Built-in Pause / Victory / Game Over menu ------------------------------------------------------------
    // region = {x, y, w, h} in window pixels (w <= 1: the whole window). Returns Quit / StopPlay when asked.
    GameMenuAction draw_game_flow_overlay(renderer::UiOverlay& ui, const platform::Input& input, math::Vec4 region,
                                          u32 win_w, u32 win_h, std::string_view title) {
        if (!game_frozen()) return GameMenuAction::None;
        if (region.z <= 1.0f || region.w <= 1.0f) {
            region = {0.0f, 0.0f, static_cast<f32>(win_w), static_cast<f32>(win_h)};
        }
        using nova::world::GameState;
        const GameState gs = game_flow_.state();
        const f32 psc = std::clamp(region.w / 1080.0f, 0.7f, 1.5f);
        ui.rect(region.x, region.y, region.z, region.w,
                gs == GameState::Lost ? Vec4{0.10f, 0.02f, 0.03f, 0.70f}
                : gs == GameState::Won ? Vec4{0.02f, 0.07f, 0.05f, 0.66f}
                                       : Vec4{0.03f, 0.04f, 0.07f, 0.62f});
        const Vec4 accent = gs == GameState::Lost ? Vec4{0.95f, 0.30f, 0.30f, 1.0f}
                          : gs == GameState::Won  ? Vec4{0.30f, 0.92f, 0.55f, 1.0f}
                                                  : Vec4{0.28f, 0.56f, 0.94f, 1.0f};
        // Button ids: 0 Resume, 1 Checkpoint, 2 Save page, 3 Load page, 4 Restart, 5 Retry, 6 Main Menu, 7 Back,
        // 9 Quit / Stop, 100+i save into slot i, 200+i load save i.
        struct Btn { std::string label; std::string sub; int id; Vec4 col; };
        std::vector<Btn> btns;
        const bool standalone = standalone_game_mode;
        const bool has_cp = game_flow_.checkpoint().valid;
        const Vec4 c_go{0.22f, 0.85f, 0.55f, 1.0f}, c_cp{0.95f, 0.78f, 0.30f, 1.0f}, c_io{0.40f, 0.70f, 0.98f, 1.0f},
                   c_rs{0.75f, 0.62f, 0.98f, 1.0f}, c_quit{0.92f, 0.32f, 0.32f, 1.0f}, c_back{0.62f, 0.68f, 0.78f, 1.0f};
        const auto& saves = game_saves();
        static constexpr std::array<std::string_view, 3> kSlots{"slot1", "slot2", "slot3"};
        std::string head;
        if (game_menu_page_ == 1) { // Save: three manual slots
            head = "SAVE GAME";
            for (usize i = 0; i < kSlots.size(); ++i) {
                const auto* info = game_save_info(kSlots[i]);
                btns.push_back({std::format("Slot {}", i + 1), info ? game_save_label(*info) : std::string("Empty"),
                                100 + static_cast<int>(i), c_io});
            }
            btns.push_back({"Back", {}, 7, c_back});
        } else if (game_menu_page_ == 2) { // Load: every save, newest first
            head = "LOAD GAME";
            const usize n = std::min<usize>(saves.size(), 6u);
            for (usize i = 0; i < n; ++i) {
                const std::string& sl = saves[i].slot;
                std::string lbl = sl == "auto" ? std::string("Autosave") : sl == "quick" ? std::string("Quicksave")
                                : sl.starts_with("slot") && sl.size() == 5u ? "Slot " + sl.substr(4) : sl;
                btns.push_back({std::move(lbl), game_save_label(saves[i]), 200 + static_cast<int>(i), c_io});
            }
            if (n == 0) btns.push_back({"No saved game", {}, -1, c_back});
            btns.push_back({"Back", {}, 7, c_back});
        } else if (gs == GameState::Paused) {
            head = "PAUSED";
            btns.push_back({"Resume  [ESC]", {}, 0, c_go});
            if (has_cp) btns.push_back({"Back to Checkpoint", {}, 1, c_cp});
            btns.push_back({"Save Game", {}, 2, c_io});
            if (!saves.empty()) btns.push_back({"Load Game", {}, 3, c_io});
            btns.push_back({"Restart Level", {}, 4, c_rs});
        } else {
            head = gs == GameState::Won ? "VICTORY" : "GAME OVER";
            btns.push_back({gs == GameState::Lost && has_cp ? "Retry from Checkpoint" : "Play Again", {}, 5, c_go});
            if (gs == GameState::Lost && has_cp) btns.push_back({"Restart Level", {}, 4, c_rs});
            if (!saves.empty()) btns.push_back({"Load Game", {}, 3, c_io});
        }
        if (game_menu_page_ == 0) {
            if (standalone && game_has_main_menu) btns.push_back({"Main Menu", {}, 6, c_back});
            btns.push_back({standalone ? "Quit Game" : "Stop Playing  [F5]", {}, 9, c_quit});
        }

        const bool big_head = game_menu_page_ == 0 && gs != GameState::Paused;
        const f32 cw = (game_menu_page_ == 0 ? 340.0f : 420.0f) * psc;
        const f32 head_h = (big_head ? 110.0f : 74.0f) * psc;
        const f32 row = (game_menu_page_ == 0 ? 46.0f : 54.0f) * psc;
        const f32 ch = head_h + static_cast<f32>(btns.size()) * row + 14.0f * psc;
        const f32 cx = region.x + (region.z - cw) * 0.5f;
        const f32 cy = region.y + std::max(8.0f, (region.w - ch) * 0.5f);
        ui.rect_rounded(cx, cy, cw, ch, 10.0f * psc, {0.08f, 0.10f, 0.14f, 0.96f}, renderer::ui_alpha(accent, 0.75f), 1.4f * psc);
        auto centered = [&](f32 y, std::string_view s, f32 size, const Vec4& col) {
            const f32 tw = ui.measure_text(s, size);
            ui.text(cx + (cw - tw) * 0.5f, y, s, size, col);
        };
        if (!big_head) {
            centered(cy + 18.0f * psc, title.empty() ? std::string_view("NOVA") : title, 17.0f * psc, {0.95f, 0.97f, 1.0f, 1.0f});
            centered(cy + 44.0f * psc, head, 11.5f * psc, {0.62f, 0.70f, 0.82f, 0.95f});
        } else {
            centered(cy + 18.0f * psc, head, 26.0f * psc, accent);
            centered(cy + 56.0f * psc, renderer::ui_fit_label(ui, game_flow_.message(), 12.5f * psc, cw - 24.0f * psc),
                     12.5f * psc, {0.92f, 0.94f, 0.98f, 1.0f});
            std::string stats = "Time " + nova::world::format_play_time(game_flow_.play_time()) +
                                std::format("   Deaths {}", game_flow_.deaths());
            if (game_flow_.lives_limited()) stats += std::format("   Lives {}", std::max(game_flow_.lives_left(), 0));
            centered(cy + 80.0f * psc, stats, 10.5f * psc, {0.62f, 0.70f, 0.82f, 0.95f});
        }
        const f32 mx = input.mouse_x(), my = input.mouse_y();
        const bool click = input.was_pressed(platform::MouseButton::Left);
        int hit = -1;
        f32 by = cy + head_h;
        for (const Btn& b : btns) {
            const f32 bx = cx + 24.0f * psc, bw = cw - 48.0f * psc, bh = row - 8.0f * psc;
            const bool live = b.id >= 0;
            const bool hov = live && mx >= bx && mx <= bx + bw && my >= by && my <= by + bh;
            ui.rect_rounded(bx, by, bw, bh, 7.0f * psc,
                            hov ? Vec4{b.col.x, b.col.y, b.col.z, 0.30f} : Vec4{0.13f, 0.16f, 0.22f, 0.95f},
                            hov ? b.col : Vec4{0.28f, 0.33f, 0.42f, 0.8f}, 1.2f * psc);
            const Vec4 txt = live ? Vec4{0.95f, 0.97f, 1.0f, 1.0f} : Vec4{0.55f, 0.60f, 0.68f, 1.0f};
            if (b.sub.empty()) {
                const f32 lw = ui.measure_text(b.label, 13.5f * psc);
                ui.text(bx + (bw - lw) * 0.5f, by + (bh - 13.5f * psc) * 0.5f - 1.0f * psc, b.label, 13.5f * psc, txt);
            } else {
                ui.text(bx + 12.0f * psc, by + 6.0f * psc, b.label, 13.0f * psc, txt);
                ui.text(bx + 12.0f * psc, by + 24.0f * psc, renderer::ui_fit_label(ui, b.sub, 10.5f * psc, bw - 24.0f * psc),
                        10.5f * psc, {0.62f, 0.70f, 0.82f, 0.95f});
            }
            if (hov && click) hit = b.id;
            by += row;
        }
        if (hit >= 200) {
            const usize i = static_cast<usize>(hit - 200);
            if (i < saves.size()) {
                const std::string slot = saves[i].slot; // game_load re-reads the list
                game_menu_page_ = 0;
                (void)game_load(slot);
            }
            return GameMenuAction::None;
        }
        if (hit >= 100) {
            (void)game_save(kSlots[static_cast<usize>(hit - 100)]);
            game_menu_page_ = 0;
            return GameMenuAction::None;
        }
        switch (hit) {
            case 0: (void)game_resume(); break;
            case 1: game_respawn_at_checkpoint(); break;
            case 2: game_menu_page_ = 1; (void)game_saves(true); break;
            case 3: game_menu_page_ = 2; (void)game_saves(true); break;
            case 4: game_request_restart(); break;
            case 5: game_retry(); break;
            case 6: return GameMenuAction::MainMenu;
            case 7: game_menu_page_ = 0; break;
            case 9: return standalone ? GameMenuAction::Quit : GameMenuAction::StopPlay;
            default: break;
        }
        return GameMenuAction::None;
    }

    // ---- Level rules (saved with the scene settings; edited in Level Wiring's side panel) ---------------------
    void draw_game_rules_panel(renderer::UiCtx& uictx, renderer::UiOverlay& ui, f32 sc) {
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col{0.95f, 0.78f, 0.30f, 1.0f};
        auto& r = game_flow_.rules;
        uictx.y += 10.0f * sc;
        ui.text(uictx.x, uictx.y, "GAME RULES", theme.font_caption * sc, theme.muted_text);
        uictx.y += 20.0f * sc;
        f32 lives = static_cast<f32>(r.lives);
        bool dirty = false;
        if (uictx.property_slider(8611, "Lives (0 = unlimited)", lives, 0.0f, 20.0f, col, "%.0f")) {
            r.lives = std::clamp(static_cast<i32>(std::lround(lives)), 0, 99);
            dirty = true;
        }
        dirty |= uictx.property_slider(8612, "Respawn Delay", r.respawn_delay, 0.5f, 15.0f, col, "%.1f s");
        bool keep = r.keep_vars_between_levels;
        if (uictx.toggle_row("Keep Variables Between Levels", keep, col)) {
            r.keep_vars_between_levels = keep;
            dirty = true;
        }
        bool autosave = r.autosave_at_checkpoint;
        if (uictx.toggle_row("Autosave at Checkpoints", autosave, col)) {
            r.autosave_at_checkpoint = autosave;
            dirty = true;
        }
        if (dirty) scene_dirty = true;
        const char* lines[] = {"Graph commands: Set Checkpoint,", "Load Level, Win Game, Lose Game,",
                               "Save Game, Load Game.", "HUD: game.lives  game.time  game.checkpoint", "HUD panels pause / victory / gameover", "replace the built-in menus."};
        for (const char* l : lines) {
            ui.text(uictx.x, uictx.y, l, theme.font_caption * sc, theme.muted_text);
            uictx.y += 16.0f * sc;
        }
        draw_audio_mix_panel(uictx, ui, sc); // Phase I.1: level music + player mixer
    }

    // ---- Helpers (internal) ----------------------------------------------------------------------------------------------
    [[nodiscard]] std::string game_level_id(const std::filesystem::path& p) {
        if (p.empty()) return {};
        ensure_vfs_initialized();
        const std::filesystem::path root = asset_vfs_.root();
        if (!root.empty()) {
            std::error_code ec;
            const auto rel = std::filesystem::relative(p, root, ec);
            if (!ec && !rel.empty() && !rel.native().starts_with(std::filesystem::path("..").native())) {
                return path_generic_utf8(rel);
            }
        }
        return path_generic_utf8(p);
    }
    [[nodiscard]] static bool game_same_path(const std::filesystem::path& a, const std::filesystem::path& b) {
        if (a.empty() || b.empty()) return false;
        std::error_code ec;
        if (std::filesystem::equivalent(a, b, ec)) return true;
        return nscene_path_for(a).lexically_normal() == nscene_path_for(b).lexically_normal();
    }
    // A scene by name: as given, under Assets, under Assets/Scenes, with .nscene or .nova.json.
    [[nodiscard]] std::filesystem::path game_resolve_level(std::string_view req) {
        ensure_vfs_initialized();
        const std::filesystem::path root = asset_vfs_.root();
        const std::filesystem::path r(req);
        std::error_code ec;
        for (const std::filesystem::path& cand : {r, root / r, root / "Scenes" / r,
                                                  root / "Scenes" / std::filesystem::path(std::string(req) + ".nscene"),
                                                  root / "Scenes" / std::filesystem::path(std::string(req) + ".nova.json"),
                                                  root / std::filesystem::path(std::string(req) + ".nscene")}) {
            if (cand.empty()) continue;
            if (std::filesystem::is_regular_file(cand, ec)) return cand;
        }
        return {};
    }

    // Game sounds stop while paused: the Effects / Voice / Ambient buses hold their voices, which resume where
    // they were. Music and Interface keep playing under the pause menu (Phase I.1).
    void game_sync_audio() noexcept {
        const bool paused = !editor_mode && game_flow_.state() == nova::world::GameState::Paused;
        if (paused == game_audio_paused_.load(std::memory_order_relaxed)) return;
        game_audio_paused_.store(paused, std::memory_order_relaxed);
        for (const audio::AudioBus b : {audio::AudioBus::Sfx, audio::AudioBus::Voice, audio::AudioBus::Ambient}) {
            audio_world_.set_bus_paused(b, paused);
        }
    }

    void game_respawn_at(const Vec3& feet, f32 yaw) {
        stop_pawn_ragdoll();
        player_dead_t_ = -1.0f;
        pawn_sys_.state.health = pawn_sys_.state.max_health;
        game_spawn_override_ = true;
        game_spawn_feet_ = feet;
        game_spawn_yaw_ = yaw;
        play_spawn_from_pawn_req = true;
    }

    // Everything a running level owns, as Stop clears it - the scene itself is replaced by the caller.
    void game_reset_play_runtime(renderer::WorldRenderer& world) {
        reset_wiring_runtime();
        script_engine_.reset_instances();
        pending_script_load_scene_.clear();
        pawn_sys_.blueprint.reset_runtime();
        pawn_sys_.clear_events();
        ai_clear();
        stop_pawn_ragdoll();
        reset_player_death();
        smart_guards_spawned_play_ = false;
        smart_nearest_interact_idx_ = -1;
        fracture_bridge_.reset();
        fracture_backend_.reset();
        fracture_sys_.clear();
        jolt_buoyancy_.reset();
        clear_houdini_fx();
        reset_fracture_mega_meshes(world);
        rigid_world_.clear();
        for (auto& e : entities) e.phys.body_id = physics::kInvalidBody;
        physics_world_dirty_ = true;
    }
    void game_after_level_loaded(renderer::WorldRenderer& world) {
        rebuild_rigid_body_world();
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        game_spawn_override_ = false;
        if (game_pending_apply_) {
            game_spawn_override_ = true;
            game_spawn_feet_ = game_pending_save_.player_pos;
            game_spawn_yaw_ = game_pending_save_.player_yaw;
        }
        play_spawn_from_pawn_req = true;
        play_mouse_captured = true;
        music_level_loaded(); // Phase I.1: crossfade to this level's music
    }
    void game_set_vars(const gameplay::actor::ActorVarMap& vars) {
        for (const auto& [k, v] : vars) actor_runtime_.set_var(k, v);
    }

    bool game_switch_level(const std::string& req, renderer::WorldRenderer& world, bool carry_vars) {
        const std::filesystem::path path = game_resolve_level(req);
        if (path.empty()) {
            toast("Load Level: scene not found: " + req);
            return false;
        }
        // Editor Play: the scene being edited is the Play-start snapshot. Keep it on disk (temp) before replacing it.
        if (!standalone_game_mode && !game_origin_saved_ && !play_snapshot_.empty()) {
            ensure_vfs_initialized();
            const std::filesystem::path root = asset_vfs_.root();
            const std::filesystem::path dir = (root.empty() ? std::filesystem::path("Saved") : root / "Saved") / "PlayOrigin";
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            const std::filesystem::path tmp = dir / "play_origin.nscene";
            std::swap(entities, play_snapshot_);
            std::swap(sky, play_sky_snapshot_);
            const bool ok = save_scene_json(tmp, true);
            std::swap(entities, play_snapshot_);
            std::swap(sky, play_sky_snapshot_);
            if (!ok) {
                toast("Load Level cancelled: could not keep the edited scene");
                return false;
            }
            game_origin_temp_ = nscene_path_for(tmp);
            game_origin_path_ = current_scene_path;
            game_origin_dirty_ = scene_dirty;
            game_origin_saved_ = true;
        }
        const bool to_origin = game_same_path(path, game_start_path_);
        const bool from_temp = to_origin && game_origin_saved_;
        gameplay::actor::ActorVarMap carry;
        if (carry_vars) carry = actor_runtime_.vars();
        game_reset_play_runtime(world);
        if (carry.empty()) script_engine_.clear_vars();
        const bool ok = load_scene_json(from_temp ? game_origin_temp_ : path, world);
        current_scene_path = to_origin ? game_start_path_ : path;
        scene_dirty = false;
        if (!ok) {
            toast("Load Level failed: " + path_generic_utf8(path));
            game_after_level_loaded(world);
            return false;
        }
        game_level_path_ = current_scene_path;
        game_on_origin_level_ = to_origin;
        game_set_vars(carry);
        game_level_entry_vars_ = std::move(carry);
        game_flow_.enter_level(game_level_id(game_level_path_));
        game_after_level_loaded(world);
        toast("Level: " + filename_utf8(game_level_path_));
        return true;
    }

    void game_restart_level(renderer::WorldRenderer& world) {
        game_reset_play_runtime(world);
        script_engine_.clear_vars();
        if (game_on_origin_level_ && !play_snapshot_.empty()) {
            entities = play_snapshot_;
            sky = play_sky_snapshot_;
        } else {
            const bool from_temp = game_on_origin_level_ && game_origin_saved_;
            if (!load_scene_json(from_temp ? game_origin_temp_ : game_level_path_, world)) {
                toast("Restart failed: " + path_generic_utf8(game_level_path_));
            }
            current_scene_path = game_level_path_;
            scene_dirty = false;
        }
        game_set_vars(game_level_entry_vars_);
        game_flow_.clear_checkpoint();
        game_after_level_loaded(world);
        toast("Level restarted");
    }

    void game_apply_save(const nova::world::GameSave& s) {
        game_flow_.restore(s);
        script_engine_.clear_vars();
        for (const auto& [k, v] : s.vars) actor_runtime_.set_var(k, v);
        for (const u64 guid : s.destroyed) {
            if (destroyed_actor_guids_.contains(guid)) continue;
            if (const int idx = find_entity_by_guid(guid); idx >= 0) destroy_actor(idx);
        }
        pawn_sys_.state.health = std::clamp(s.player_health, 1.0f, std::max(pawn_sys_.state.max_health, 1.0f));
        toast("Game loaded (" + nova::world::format_play_time(s.play_time) + ")");
    }

    nova::world::GameFlow game_flow_{};
    std::string game_pending_level_{};            // LoadLevel / LoadGame target, run by tick_game_flow
    bool game_pending_restart_ = false;
    bool game_pending_apply_ = false;             // game_pending_save_ waits for the reloaded level
    nova::world::GameSave game_pending_save_{};
    bool game_spawn_override_ = false;            // next player spawn at game_spawn_feet_ (checkpoint / save)
    Vec3 game_spawn_feet_{0.0f, 0.0f, 0.0f};
    f32 game_spawn_yaw_ = 0.0f;
    std::filesystem::path game_start_path_{};     // the scene Play started on
    std::filesystem::path game_level_path_{};     // the level being played now
    bool game_on_origin_level_ = true;            // playing the Play-start scene (restart = Play snapshot)
    bool game_origin_saved_ = false;              // editor Play left the edited scene: it waits in the temp file
    std::filesystem::path game_origin_temp_{};
    std::filesystem::path game_origin_path_{};
    bool game_origin_dirty_ = false;
    gameplay::actor::ActorVarMap game_level_entry_vars_{}; // variables the level started with (Restart Level)
    bool game_pending_new_ = false;               // New Game, run by tick_game_flow
    int game_menu_page_ = 0;                      // built-in menu: 0 main, 1 save slots, 2 load list
    std::vector<nova::world::GameSaveInfo> game_saves_cache_{};
    std::chrono::steady_clock::time_point game_saves_t_{};
    bool game_saves_read_ = false;
    std::atomic<bool> game_audio_paused_{false};  // the game buses are paused (game_sync_audio)
