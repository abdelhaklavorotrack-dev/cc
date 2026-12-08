// =====================================================================================
//  NOVA PRISM Studio :: 26_actor_studio.inl
//  Unified NOVA Actor Studio (Floating / Chrome-Tab Dockable Window)
//   - Opened via Double-Click on any .nova.actor.json / .nova.prefab.json in Content Browser
//     OR via "Open in Actor Studio" in the minimal Scene Inspector.
//   - Dynamic Component-Driven Tabs: tabs appear ONLY for components present on this Actor
//     (Overview, Graph, Physics/Ragdoll, Animator, Audio/FX, UI, AI). Graph = node canvas in 26b.
//   - Save & Sync All Instances updates disk asset + live scene instances seamlessly.
// =====================================================================================

    struct ActorStudioState {
        bool dirty = false;
        int active_tab = 0;       // 0=Overview, 1=Graph, 2=Physics, 3=Animator, 4=Audio/FX, 5=UI, 6=AI
        int selected_comp = 0;    // 0..11 component index highlighted in Overview
        bool add_comp_open = false;
        std::filesystem::path file_path{};
        std::string rel_path{};
        int bound_entity_idx = -1;
        gameplay::actor::ActorAsset asset{};
        gameplay::actor::ActorGraphRuntime sim_runtime{}; // Quick Event Simulator state; never part of the asset
        nova::editor::SnapshotHistory history{100};       // Ctrl+Z inside Actor Studio (asset edits, not scene)
        gameplay::actor::ActorAsset base_asset{};         // version scene instances were last synced from
        bool kb_focus = false;                            // last click landed inside the Actor Studio window
        std::string last_test_log{};
        // Character tab: clip names bound in the character the actor spawns as (loaded on request).
        std::vector<std::string> char_clips{};
        std::string char_clips_src{};
        bool char_clips_loaded = false;
    } actor_studio_{};

    // New document in Actor Studio: undo history and override base start at the freshly loaded asset.
    void reset_actor_studio_history() {
        actor_studio_.history.reset(gameplay::actor::serialize_actor_json(actor_studio_.asset));
        actor_studio_.base_asset = actor_studio_.asset;
        actor_studio_.kb_focus = true;
        reset_actor_graph_canvas();
    }

    [[nodiscard]] bool actor_studio_owns_undo() const noexcept {
        return actor_studio_.kb_focus && win_actor_studio_.open && !win_actor_studio_.minimized &&
               (!win_actor_studio_.docked || active_dock_tab_ == 9);
    }

    void actor_studio_undo(bool redo) {
        const std::string label(redo ? actor_studio_.history.redo_label() : actor_studio_.history.undo_label());
        const auto state = redo ? actor_studio_.history.redo() : actor_studio_.history.undo();
        if (!state) {
            toast(redo ? "Actor Studio: nothing to redo" : "Actor Studio: nothing to undo");
            return;
        }
        gameplay::actor::ActorAsset restored{};
        if (!gameplay::actor::deserialize_actor_json(*state, restored)) return;
        actor_studio_.asset = std::move(restored);
        actor_studio_.sim_runtime.reset();
        actor_studio_.dirty = true;
        toast(std::string(redo ? "Actor Studio Redo: " : "Actor Studio Undo: ") + label);
    }

    // Legacy `X.nova.prefab.json` files are only readable by the legacy spawner, so Actor Studio never writes
    // v2 data into them. Edits go to a sidecar `X.nova.actor.json`; geometry keeps coming from the prefab.
    static constexpr std::string_view kLegacyPrefabSuffix = ".nova.prefab.json";
    static constexpr std::string_view kActorSuffix = ".nova.actor.json";

    [[nodiscard]] static std::filesystem::path actor_sidecar_for(const std::filesystem::path& p) {
        const std::string fn = p.filename().string();
        if (!fn.ends_with(kLegacyPrefabSuffix)) return p;
        return p.parent_path() / (fn.substr(0, fn.size() - kLegacyPrefabSuffix.size()) + std::string(kActorSuffix));
    }

    [[nodiscard]] static std::filesystem::path legacy_prefab_for(const std::filesystem::path& p) {
        const std::string fn = p.filename().string();
        if (!fn.ends_with(kActorSuffix)) return p;
        return p.parent_path() / (fn.substr(0, fn.size() - kActorSuffix.size()) + std::string(kLegacyPrefabSuffix));
    }

    // Play mode restores `entities` on Stop but not the disk, so asset writes during Play would desync them.
    [[nodiscard]] bool actor_asset_writes_allowed(std::string_view what) {
        if (editor_mode) return true;
        toast("Stop Play mode before " + std::string(what));
        return false;
    }

    // Copies the exposed Smart Actor parameters of a scene entity into an asset (inverse of the scene sync).
    static void apply_entity_params_to_asset(const CraftEntity& e, gameplay::actor::ActorAsset& a) {
        using namespace gameplay::actor;
        a.name = e.name;
        if (a.health) {
            a.health->max_health = e.smart->max_health;
            a.health->destructible = e.smart->destructible;
            a.health->explosive = e.smart->explosive;
            a.health->blast_radius = e.smart->blast_radius;
            a.health->blast_tnt_kg = e.smart->blast_tnt_kg;
        }
        if (a.motion) {
            a.motion->open_amount = e.smart->open_amount;
            a.motion->open_speed = e.smart->open_speed;
            if (e.smart->role == SmartActorRole::InteractiveDoor)
                a.motion->mode = e.smart->door_sliding ? MotionMode::Slide : MotionMode::Hinge;
        }
        if (a.interaction) {
            a.interaction->interactable = e.smart->interactable;
            a.interaction->prompt = e.smart->interact_prompt;
            a.interaction->trigger_radius = e.smart->trigger_radius;
            a.interaction->auto_trigger = e.smart->auto_trigger;
            a.interaction->locked = e.smart->locked_actor;
            a.interaction->one_shot = e.smart->trigger_one_shot;
        }
        if (a.ai) {
            a.ai->cover_slot = e.smart->ai_cover_slot;
            a.ai->vaultable = e.smart->vaultable;
            a.ai->scan_arc_deg = e.smart->scan_arc_deg;
            a.ai->scan_range = e.smart->scan_range;
            a.ai->scan_speed = e.smart->scan_speed;
            a.ai->pawn_asset = e.smart->ai_pawn_asset;
            a.ai->brain = e.smart->ai_brain;
        }
        if (!e.script_path.empty()) {
            a.script = ScriptComponent{e.script_path, e.script_enabled, e.script_run_in_editor};
        }
    }

    // Build an ActorAsset snapshot from a live scene CraftEntity (for editing unsaved/legacy actors)
    [[nodiscard]] gameplay::actor::ActorAsset actor_asset_from_entity(const CraftEntity& e) const {
        using namespace gameplay::actor;
        ActorAsset a{};
        if (!e.smart->prefab_path.empty()) {
            const auto abs = asset_vfs_.root() / std::filesystem::path(e.smart->prefab_path);
            const auto sidecar = actor_sidecar_for(abs);
            std::error_code ec;
            if (sidecar != abs && std::filesystem::exists(sidecar, ec) && load_actor_file(sidecar, a)) return a;
            if (load_actor_file(abs, a)) return a;
        }
        // Fallback: synthesize clean component asset from CraftEntity::smart
        const char* tid = "";
        switch (e.smart->role) {
            case SmartActorRole::ExplosiveBarrel:  tid = "explosive_barrel"; break;
            case SmartActorRole::InteractiveDoor:  tid = "interactive_door"; break;
            case SmartActorRole::TacticalCover:    tid = "tactical_cover"; break;
            case SmartActorRole::SecurityTurret:   tid = "security_turret"; break;
            case SmartActorRole::KeypadSwitch:     tid = "keypad_switch"; break;
            case SmartActorRole::TriggerZone:      tid = "trigger_zone"; break;
            case SmartActorRole::EnemyGuard:       tid = "enemy_guard"; break;
            case SmartActorRole::MedkitPickup:     tid = "medkit_pickup"; break;
            case SmartActorRole::ElevatorPlatform: tid = "elevator_platform"; break;
            default:                               tid = "custom"; break;
        }
        a = make_actor_template(tid);
        apply_entity_params_to_asset(e, a);
        return a;
    }

    // Writes an asset's exposed parameters onto one scene entity (inverse of apply_entity_params_to_asset).
    static void write_actor_params_to_entity(const gameplay::actor::ActorAsset& a, CraftEntity& e) {
        using namespace gameplay::actor;
        e.smart->enabled = true;
        if (a.health) {
            e.smart->max_health = a.health->max_health;
            e.smart->health = std::min(e.smart->health, e.smart->max_health);
            e.smart->destructible = a.health->destructible;
            e.smart->explosive = a.health->explosive;
            e.smart->blast_radius = a.health->blast_radius;
            e.smart->blast_tnt_kg = a.health->blast_tnt_kg;
        } else {
            e.smart->destructible = false;
            e.smart->explosive = false;
        }
        if (a.motion) {
            e.smart->open_amount = a.motion->open_amount;
            e.smart->open_speed = a.motion->open_speed;
            e.smart->door_sliding = (a.motion->mode == MotionMode::Slide);
        }
        if (a.interaction) {
            e.smart->interactable = a.interaction->interactable;
            e.smart->interact_prompt = a.interaction->prompt;
            e.smart->trigger_radius = a.interaction->trigger_radius;
            e.smart->auto_trigger = a.interaction->auto_trigger;
            e.smart->locked_actor = a.interaction->locked;
            e.smart->trigger_one_shot = a.interaction->one_shot;
            if (a.interaction->pickup_heal > 0.0f) e.smart->max_health = a.interaction->pickup_heal;
        }
        if (a.ai) {
            e.smart->ai_cover_slot = a.ai->cover_slot;
            e.smart->vaultable = a.ai->vaultable;
            e.smart->scan_arc_deg = a.ai->scan_arc_deg;
            e.smart->scan_range = a.ai->scan_range;
            e.smart->scan_speed = a.ai->scan_speed;
            e.smart->ai_pawn_asset = a.ai->pawn_asset;
            e.smart->ai_brain = a.ai->brain;
        }
        if (a.script) {
            e.script_path = a.script->script_path;
            e.script_enabled = a.script->enabled;
            e.script_run_in_editor = a.script->run_in_editor;
        }
    }

    // Apply an edited ActorAsset onto matching scene instances.
    // keep_instance_overrides: each instance keeps the fields it changed relative to actor_studio_.base_asset
    // (the version instances were last synced from) and takes every other field from `a`. Pass false for a
    // freshly spawned instance that must match `a` exactly.
    int sync_actor_asset_to_scene(const gameplay::actor::ActorAsset& a, const std::string& match_rel, int bound_idx,
                                  bool keep_instance_overrides = true) {
        using namespace gameplay::actor;
        if (keep_instance_overrides) prefab_ref_cache_.clear(); // the asset file was just written
        int count = 0;
        for (usize i = 0; i < entities.size(); ++i) {
            auto& e = entities[i];
            const bool linked = !match_rel.empty() && e.smart->enabled && e.smart->prefab_path == match_rel;
            const bool match = (static_cast<int>(i) == bound_idx) || linked;
            if (!match) continue;
            const CraftEntity* ref = (keep_instance_overrides && linked) ? prefab_reference_for(e) : nullptr;
            if (ref) {
                // Saved overrides mask (captured before the write) decides what the instance keeps.
                (void)nova::editor::merge_from_prefab(smart_override_fields(), e, *ref, e.smart->override_mask);
                e.smart->health = std::min(e.smart->health, e.smart->max_health);
                e.smart->overrides_known = true;
            } else if (keep_instance_overrides) {
                ActorAsset view = actor_studio_.base_asset;
                apply_entity_params_to_asset(e, view);
                const ActorPropertyOverrides ov = compute_property_overrides(actor_studio_.base_asset, view);
                write_actor_params_to_entity(apply_property_overrides(a, ov), e);
            } else {
                write_actor_params_to_entity(a, e);
            }
            ++count;
        }
        return count;
    }

    // Saves the open Actor. Linked scene instances follow the new version in every field they don't override
    // (plus the bound entity, if any). Returns false if the file could not be written.
    [[nodiscard]] bool save_open_actor_and_follow(const gameplay::actor::ActorAsset& a, int bound_idx, int* out_synced) {
        capture_prefab_overrides(actor_studio_.rel_path);
        if (!gameplay::actor::save_actor_file(actor_studio_.file_path, a)) return false;
        actor_studio_.dirty = false;
        asset_vfs_.request_rescan();
        push_undo("Save Actor " + a.name);
        // Opened from an entity: the asset was built from that instance, so it no longer overrides anything.
        if (bound_idx >= 0 && bound_idx < static_cast<int>(entities.size())) {
            auto& be = entities[static_cast<usize>(bound_idx)];
            if (!actor_studio_.rel_path.empty() && be.smart->prefab_path == actor_studio_.rel_path) be.smart->override_mask = 0u;
        }
        const int n = sync_actor_asset_to_scene(a, actor_studio_.rel_path, bound_idx);
        actor_studio_.base_asset = a; // instances now derive from this version
        if (out_synced) *out_synced = n;
        return true;
    }

    void open_actor_studio_file(const std::filesystem::path& abs_path) {
        // Opening either half of a legacy pair edits the sidecar; instances keep matching by the prefab path.
        const auto legacy = legacy_prefab_for(abs_path);
        const auto sidecar = actor_sidecar_for(legacy);
        std::error_code ec;
        const bool has_legacy = legacy != sidecar && std::filesystem::exists(legacy, ec);
        const auto load_from = std::filesystem::exists(sidecar, ec) ? sidecar : abs_path;
        gameplay::actor::ActorAsset loaded{};
        if (!gameplay::actor::load_actor_file(load_from, loaded)) {
            toast("Could not open Actor file: " + abs_path.filename().string());
            return;
        }
        actor_studio_.asset = std::move(loaded);
        actor_studio_.sim_runtime.reset();
        reset_actor_studio_history();
        actor_studio_.file_path = has_legacy ? sidecar : actor_sidecar_for(abs_path);
        actor_studio_.bound_entity_idx = -1;
        actor_studio_.dirty = false;
        actor_studio_.active_tab = 0;
        actor_studio_.add_comp_open = false;
        actor_studio_.last_test_log.clear();
        const auto match_path = has_legacy ? legacy : abs_path;
        const auto rel = std::filesystem::relative(match_path, asset_vfs_.root(), ec);
        actor_studio_.rel_path = (!ec && !rel.empty()) ? rel.generic_string() : match_path.filename().string();
        show_actor_studio_window();
        toast("Opened Actor Studio: " + actor_studio_.asset.name);
    }

    // Opens as a docked tab next to the viewport (same rule as Material Graph); an already floating
    // Actor Studio stays where the user put it.
    void show_actor_studio_window() {
        const bool was_open = win_actor_studio_.open;
        win_actor_studio_.open = true;
        win_actor_studio_.minimized = false;
        win_actor_studio_.z_order = ++floating_z_counter_;
        if (!was_open) {
            dock_window_as_tab(9, dock_split_mode_);
        } else if (win_actor_studio_.docked) {
            active_dock_tab_ = 9;
            viewport_maximized = false;
        }
    }

    void open_actor_studio_entity(int ent_idx) {
        if (ent_idx < 0 || ent_idx >= static_cast<int>(entities.size())) return;
        const auto& e = entities[static_cast<usize>(ent_idx)];
        actor_studio_.asset = actor_asset_from_entity(e);
        actor_studio_.sim_runtime.reset();
        reset_actor_studio_history();
        actor_studio_.bound_entity_idx = ent_idx;
        actor_studio_.rel_path = e.smart->prefab_path;
        actor_studio_.file_path = e.smart->prefab_path.empty()
            ? (asset_vfs_.root() / "Prefabs" / (sanitize_prefab_stem(e.name) + ".nova.actor.json"))
            : actor_sidecar_for(asset_vfs_.root() / std::filesystem::path(e.smart->prefab_path));
        actor_studio_.dirty = false;
        actor_studio_.active_tab = 0;
        actor_studio_.add_comp_open = false;
        actor_studio_.last_test_log.clear();
        show_actor_studio_window();
    }

    void draw_actor_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                  const platform::Input& input, const renderer::Camera& cam, f32 sc,
                                  bool is_focused, bool lmb_dbl) {
        using namespace gameplay::actor;
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col_smart{0.18f, 0.94f, 0.72f, 1.0f};
        const Vec4 col_accent = theme.accent;
        const Vec4 col_amber  = theme.warning;
        const Vec4 col_danger = theme.danger;
        const Vec4 col_text   = theme.text;
        const Vec4 col_muted  = theme.muted_text;
        const Vec4 col_border = theme.border;
        const Vec4 col_card   = theme.card;
        const Vec4 col_well   = renderer::ui_alpha(renderer::kNovaStudioTheme.well, 0.92f);

        const std::string title = "NOVA Actor Studio  —  " + actor_studio_.asset.name + (actor_studio_.dirty ? " *" : "");
        if (!uictx.begin_floating_window(win_actor_studio_, title, renderer::UiIcon::Layers, col_smart,
                                         floating_z_counter_, is_focused, lmb_dbl, 0.0f)) {
            return;
        }

        auto& a = actor_studio_.asset;
        const f32 x0 = uictx.x;
        const f32 w0 = uictx.w;
        const f32 bh = 24.0f * sc;

        // ---- 1. Top Toolbar: Category + Component Count | Save | Save & Sync | Spawn Copy ----
        {
            const f32 y0 = uictx.y;
            const std::string meta = std::format("{}  ·  {} Components  ·  {} Rules",
                                                 a.category, a.component_count(), a.graph.rules.size());
            ui.text(x0 + 4.0f * sc, uictx.text_y(y0, bh, theme.font_caption * sc), meta, theme.font_caption * sc, col_muted);

            const f32 bw_s = 74.0f * sc;
            const f32 bw_sy = 112.0f * sc;
            const f32 bw_sp = 92.0f * sc;
            const f32 rx = x0 + w0 - (bw_s + bw_sy + bw_sp + 12.0f * sc);
            if (uictx.button_at(rx, y0, bw_s, bh, "Save", false, col_smart, theme.font_label) &&
                actor_asset_writes_allowed("saving actors")) {
                int n = 0;
                if (save_open_actor_and_follow(a, -1, &n)) {
                    toast(std::format("Saved Actor -> {} ({} scene instance(s) updated, overrides kept)",
                                      actor_studio_.file_path.filename().string(), n));
                } else {
                    toast("Failed to save Actor -> " + actor_studio_.file_path.filename().string());
                }
            }
            if (uictx.button_at(rx + bw_s + 6.0f * sc, y0, bw_sy, bh, "Save & Sync", false, col_accent, theme.font_label) &&
                actor_asset_writes_allowed("syncing actors")) {
                int n = 0;
                if (save_open_actor_and_follow(a, actor_studio_.bound_entity_idx, &n)) {
                    toast(std::format("Saved & synced {} scene instance(s) (their own overrides kept)", n));
                } else {
                    toast("Failed to save Actor -> " + actor_studio_.file_path.filename().string());
                }
            }
            if (uictx.button_at(rx + bw_s + bw_sy + 12.0f * sc, y0, bw_sp, bh, "Spawn Copy", false, col_amber, theme.font_label) &&
                actor_asset_writes_allowed("spawning a saved copy")) {
                if (save_open_actor_and_follow(a, -1, nullptr)) {
                    const Vec3 cf = math::normalize(cam.target - cam.position);
                    Vec3 sp = cam.position + cf * 4.2f;
                    sp.y = ground_height_at(sp.x, sp.z);
                    push_undo("Spawn " + a.name);
                    std::error_code ec;
                    if (std::filesystem::exists(legacy_prefab_for(actor_studio_.file_path), ec)) {
                        // Geometry from the legacy prefab, parameters from the sidecar just saved.
                        (void)spawn_smart_actor_from_file(actor_studio_.file_path, sp, 0.0f, world);
                    } else {
                        SmartActorRole r = SmartActorRole::CustomPrefab;
                        if (a.template_id == "explosive_barrel") r = SmartActorRole::ExplosiveBarrel;
                        else if (a.template_id == "interactive_door") r = SmartActorRole::InteractiveDoor;
                        else if (a.template_id == "tactical_cover") r = SmartActorRole::TacticalCover;
                        else if (a.template_id == "security_turret") r = SmartActorRole::SecurityTurret;
                        else if (a.template_id == "keypad_switch") r = SmartActorRole::KeypadSwitch;
                        else if (a.template_id == "trigger_zone") r = SmartActorRole::TriggerZone;
                        else if (a.template_id == "enemy_guard") r = SmartActorRole::EnemyGuard;
                        else if (a.template_id == "medkit_pickup") r = SmartActorRole::MedkitPickup;
                        else if (a.template_id == "elevator_platform") r = SmartActorRole::ElevatorPlatform;
                        spawn_starter_smart_actor(r, sp, 0.0f, world);
                        (void)sync_actor_asset_to_scene(a, {}, selected, /*keep_instance_overrides=*/false);
                    }
                }
            }
            uictx.y += bh + 8.0f * sc;
        }

        // ---- 2. Dynamic Component-Driven Tab Strip (tabs exist ONLY for active components!) ----
        struct StudioTabDef { int id; const char* lbl; Vec4 tint; };
        std::vector<StudioTabDef> tabs;
        tabs.push_back({0, "Overview", col_smart});
        tabs.push_back({1, "Graph",    col_amber});
        if (a.has_physics_tab())  tabs.push_back({2, a.ragdoll ? "Physics / Ragdoll" : "Physics", theme.domain_physics});
        if (a.has_animator_tab()) tabs.push_back({3, "Character", col_accent});
        if (a.has_audio_fx_tab()) tabs.push_back({4, "Audio / FX", Vec4{0.23f, 0.88f, 0.55f, 1.0f}});
        if (a.has_ui_tab())       tabs.push_back({5, "UI Widget", Vec4{0.76f, 0.48f, 1.0f, 1.0f}});
        if (a.has_ai_tab())       tabs.push_back({6, "AI / Markup", col_danger});

        bool tab_valid = false;
        for (const auto& t : tabs) if (t.id == actor_studio_.active_tab) tab_valid = true;
        if (!tab_valid) actor_studio_.active_tab = 0;

        {
            f32 tx = x0;
            const f32 ty = uictx.y;
            const f32 th = 25.0f * sc;
            for (const auto& t : tabs) {
                const f32 tw = ui.measure_text(t.lbl, theme.font_label * sc) + 22.0f * sc;
                const bool on = (actor_studio_.active_tab == t.id);
                if (uictx.button_at(tx, ty, tw, th, t.lbl, on, t.tint, theme.font_label)) {
                    actor_studio_.active_tab = t.id;
                }
                tx += tw + 5.0f * sc;
            }
            uictx.y += th + 8.0f * sc;
            ui.rect(x0, uictx.y - 3.0f * sc, w0, 1.0f * sc, col_border);
            uictx.y += 4.0f * sc;
        }

        // ---- 3. Active Tab Content ----
        const f32 body_y = uictx.y;
        // Window h is stored unscaled; convert to pixels so the body ends at the real bottom edge (floating or docked).
        const f32 body_h = std::max(220.0f * sc, win_actor_studio_.y + win_actor_studio_.h * sc - body_y - 14.0f * sc);

        if (actor_studio_.active_tab == 0) {
            // === TAB 0: OVERVIEW (Left: Component Tree + Add Component | Right: Selected Component Properties) ===
            const f32 left_w = std::clamp(w0 * 0.34f, 200.0f * sc, 270.0f * sc);
            const f32 right_x = x0 + left_w + 12.0f * sc;
            const f32 right_w = std::max(180.0f * sc, w0 - left_w - 12.0f * sc);

            ui.rect_rounded(x0, body_y, left_w, body_h, 6.0f * sc, col_well, col_border, 1.0f * sc);
            ui.rect_rounded(right_x, body_y, right_w, body_h, 6.0f * sc, col_well, col_border, 1.0f * sc);

            f32 ly = body_y + 10.0f * sc;
            ui.text(x0 + 10.0f * sc, ly, "COMPONENTS", theme.font_caption * sc, col_muted);
            ly += 18.0f * sc;

            struct CompRow { int idx; const char* name; bool present; Vec4 tint; };
            const CompRow crows[] = {
                {0,  "Visual / Parts",     a.visual.has_value(),      col_accent},
                {1,  "Physics & Collider", a.physics.has_value(),     theme.domain_physics},
                {2,  "Health & Blast",     a.health.has_value(),      col_danger},
                {3,  "Motion Actuator",    a.motion.has_value(),      col_smart},
                {4,  "Interaction / Trig", a.interaction.has_value(), col_smart},
                {5,  "Animator",           a.animator.has_value(),    col_accent},
                {6,  "Active Ragdoll",     a.ragdoll.has_value(),     col_amber},
                {7,  "Audio Slots",        a.audio.has_value(),       Vec4{0.23f, 0.88f, 0.55f, 1.0f}},
                {8,  "VFX Slots",          a.vfx.has_value(),         col_amber},
                {9,  "UI Widget",          a.ui_widget.has_value(),   Vec4{0.76f, 0.48f, 1.0f, 1.0f}},
                {10, "AI & Tactical",      a.ai.has_value(),          col_danger},
                {11, "Lua Script",         a.script.has_value(),      theme.domain_script},
            };

            for (const auto& cr : crows) {
                if (!cr.present) continue;
                const bool sel = (actor_studio_.selected_comp == cr.idx);
                const f32 rw = left_w - 44.0f * sc;
                if (uictx.button_at(x0 + 8.0f * sc, ly, rw, 22.0f * sc, cr.name, sel, cr.tint, theme.font_caption)) {
                    actor_studio_.selected_comp = cr.idx;
                }
                if (cr.idx != 0) { // keep Visual root
                    if (uictx.button_at(x0 + 12.0f * sc + rw, ly, 24.0f * sc, 22.0f * sc, "x", false, col_muted, theme.font_caption)) {
                        if (cr.idx == 1) a.physics.reset();
                        else if (cr.idx == 2) a.health.reset();
                        else if (cr.idx == 3) a.motion.reset();
                        else if (cr.idx == 4) a.interaction.reset();
                        else if (cr.idx == 5) a.animator.reset();
                        else if (cr.idx == 6) a.ragdoll.reset();
                        else if (cr.idx == 7) a.audio.reset();
                        else if (cr.idx == 8) a.vfx.reset();
                        else if (cr.idx == 9) a.ui_widget.reset();
                        else if (cr.idx == 10) a.ai.reset();
                        else if (cr.idx == 11) a.script.reset();
                        actor_studio_.dirty = true;
                    }
                }
                ly += 25.0f * sc;
            }

            ly += 6.0f * sc;
            if (uictx.button_at(x0 + 8.0f * sc, ly, left_w - 16.0f * sc, 23.0f * sc,
                                actor_studio_.add_comp_open ? "- Add Component" : "+ Add Component",
                                actor_studio_.add_comp_open, col_smart, theme.font_caption)) {
                actor_studio_.add_comp_open = !actor_studio_.add_comp_open;
            }
            ly += 27.0f * sc;
            if (actor_studio_.add_comp_open) {
                for (const auto& cr : crows) {
                    if (cr.present || ly > body_y + body_h - 24.0f * sc) continue;
                    if (uictx.button_at(x0 + 12.0f * sc, ly, left_w - 24.0f * sc, 20.0f * sc,
                                        std::string("+ ") + cr.name, false, cr.tint, theme.font_caption)) {
                        if (cr.idx == 1) a.physics = PhysicsComponent{};
                        else if (cr.idx == 2) a.health = HealthComponent{};
                        else if (cr.idx == 3) a.motion = MotionComponent{};
                        else if (cr.idx == 4) a.interaction = InteractionComponent{};
                        else if (cr.idx == 5) a.animator = AnimatorComponent{};
                        else if (cr.idx == 6) a.ragdoll = RagdollComponent{};
                        else if (cr.idx == 7) a.audio = AudioComponent{{{"interact", "ping", 1.0f, 1.0f}}};
                        else if (cr.idx == 8) a.vfx = VfxComponent{{{"hit", "crack_burst", 1.0f}}};
                        else if (cr.idx == 9) a.ui_widget = UiWidgetComponent{};
                        else if (cr.idx == 10) a.ai = AiComponent{};
                        else if (cr.idx == 11) a.script = ScriptComponent{};
                        actor_studio_.selected_comp = cr.idx;
                        actor_studio_.add_comp_open = false;
                        actor_studio_.dirty = true;
                    }
                    ly += 22.0f * sc;
                }
            }

            // Right pane: Properties of selected component + Quick Event Test Bar
            const f32 saved_x = uictx.x, saved_w = uictx.w;
            uictx.x = right_x + 12.0f * sc;
            uictx.w = right_w - 24.0f * sc;
            uictx.y = body_y + 10.0f * sc;
            ui.text(uictx.x, uictx.y, "COMPONENT DEFAULTS", theme.font_caption * sc, col_muted);
            uictx.y += 20.0f * sc;

            const int sc_i = actor_studio_.selected_comp;
            if (sc_i == 0 && a.visual) {
                ui.text(uictx.x, uictx.y, std::format("Parts: {}  |  Shadows: {}  |  Visible in Play: {}",
                        a.visual->parts.size(), a.visual->casts_shadow ? "ON" : "OFF",
                        a.visual->visible_in_play ? "ON" : "OFF"), theme.font_body * sc, col_text);
                uictx.y += 24.0f * sc;
                if (uictx.button_at(uictx.x, uictx.y, 140.0f * sc, 22.0f * sc,
                                    a.visual->casts_shadow ? "Casts Shadow: ON" : "Casts Shadow: OFF",
                                    a.visual->casts_shadow, col_accent, theme.font_caption)) {
                    a.visual->casts_shadow = !a.visual->casts_shadow; actor_studio_.dirty = true;
                }
                if (uictx.button_at(uictx.x + 148.0f * sc, uictx.y, 150.0f * sc, 22.0f * sc,
                                    a.visual->visible_in_play ? "Visible in Play: ON" : "Visible in Play: OFF",
                                    a.visual->visible_in_play, col_smart, theme.font_caption)) {
                    a.visual->visible_in_play = !a.visual->visible_in_play; actor_studio_.dirty = true;
                }
                uictx.y += 30.0f * sc;
                for (const auto& pt : a.visual->parts) {
                    ui.text(uictx.x + 4.0f * sc, uictx.y,
                            std::format("• {}  [{}]{}", pt.name, pt.mesh_tag, pt.is_light ? "  (Light)" : ""),
                            theme.font_caption * sc, col_text);
                    uictx.y += 18.0f * sc;
                }
            } else if (sc_i == 2 && a.health) {
                actor_studio_.dirty |= uictx.property_slider(8501, "Max Health", a.health->max_health, 10.0f, 500.0f, col_amber, "%.0f HP");
                if (uictx.button_at(uictx.x, uictx.y, 140.0f * sc, 22.0f * sc,
                                    a.health->explosive ? "Explosive: ON" : "Explosive: OFF",
                                    a.health->explosive, col_danger, theme.font_caption)) {
                    a.health->explosive = !a.health->explosive; actor_studio_.dirty = true;
                }
                uictx.y += 28.0f * sc;
                if (a.health->explosive) {
                    actor_studio_.dirty |= uictx.property_slider(8502, "Blast Radius", a.health->blast_radius, 2.0f, 22.0f, col_danger, "%.1f m");
                    actor_studio_.dirty |= uictx.property_slider(8503, "Blast TNT", a.health->blast_tnt_kg, 0.5f, 25.0f, col_danger, "%.1f kg");
                }
            } else if (sc_i == 3 && a.motion) {
                static const char* mmodes[4] = {"Hinge", "Slide", "Lift", "Spin"};
                if (uictx.button_at(uictx.x, uictx.y, 160.0f * sc, 22.0f * sc,
                                    std::string("Motion: ") + mmodes[static_cast<int>(a.motion->mode) % 4],
                                    true, col_smart, theme.font_caption)) {
                    a.motion->mode = static_cast<MotionMode>((static_cast<int>(a.motion->mode) + 1) % 4);
                    actor_studio_.dirty = true;
                }
                uictx.y += 28.0f * sc;
                actor_studio_.dirty |= uictx.property_slider(8504, "Amount", a.motion->open_amount, 0.4f, 150.0f, col_smart, "%.1f");
                actor_studio_.dirty |= uictx.property_slider(8505, "Speed", a.motion->open_speed, 0.5f, 10.0f, col_accent, "%.1f");
            } else if (sc_i == 4 && a.interaction) {
                actor_studio_.dirty |= uictx.property_slider(8506, "Trigger Radius", a.interaction->trigger_radius, 0.8f, 12.0f, col_smart, "%.1f m");
                if (uictx.button_at(uictx.x, uictx.y, 130.0f * sc, 22.0f * sc,
                                    a.interaction->locked ? "Locked: YES" : "Locked: NO",
                                    a.interaction->locked, col_danger, theme.font_caption)) {
                    a.interaction->locked = !a.interaction->locked; actor_studio_.dirty = true;
                }
                if (uictx.button_at(uictx.x + 138.0f * sc, uictx.y, 145.0f * sc, 22.0f * sc,
                                    a.interaction->auto_trigger ? "Auto-Trigger: ON" : "Auto-Trigger: OFF",
                                    a.interaction->auto_trigger, col_accent, theme.font_caption)) {
                    a.interaction->auto_trigger = !a.interaction->auto_trigger; actor_studio_.dirty = true;
                }
                uictx.y += 28.0f * sc;
            } else if (sc_i == 11 && a.script) {
                ui.text(uictx.x, uictx.y, "Script: " + (a.script->script_path.empty() ? "(none)" : a.script->script_path),
                        theme.font_body * sc, col_text);
                uictx.y += 24.0f * sc;
                if (actor_studio_.bound_entity_idx >= 0 &&
                    uictx.button_at(uictx.x, uictx.y, 190.0f * sc, 23.0f * sc, "+ Generate Event Script (.lua)", false, theme.domain_script, theme.font_caption)) {
                    if (create_smart_actor_event_script(actor_studio_.bound_entity_idx)) {
                        a.script->script_path = entities[static_cast<usize>(actor_studio_.bound_entity_idx)].script_path;
                        actor_studio_.dirty = true;
                    }
                }
            } else {
                ui.text(uictx.x, uictx.y, "Use the dedicated tab above to edit this component's full settings.",
                        theme.font_body * sc, col_muted);
            }

            // Bottom Event Test Simulator Strip (test Event Graph directly inside Actor Studio!)
            const f32 sim_y = body_y + body_h - 62.0f * sc;
            ui.rect(right_x + 8.0f * sc, sim_y - 6.0f * sc, right_w - 16.0f * sc, 1.0f * sc, col_border);
            ui.text(uictx.x, sim_y, "QUICK EVENT SIMULATOR", theme.font_caption * sc, col_muted);
            const ActorEvent sim_evs[4] = {ActorEvent::OnInteract, ActorEvent::OnDamaged, ActorEvent::OnDeath, ActorEvent::OnSpotted};
            const f32 sbw = (uictx.w - 18.0f * sc) / 4.0f;
            for (int k = 0; k < 4; ++k) {
                if (uictx.button_at(uictx.x + k * (sbw + 6.0f * sc), sim_y + 16.0f * sc, sbw, 22.0f * sc,
                                    actor_event_name(sim_evs[k]), false, col_amber, theme.font_caption)) {
                    actor_studio_fire_sim_event(sim_evs[k], cam);
                }
            }
            if (!actor_studio_.last_test_log.empty()) {
                ui.text(uictx.x, sim_y + 42.0f * sc, actor_studio_.last_test_log, theme.font_caption * sc, col_smart);
            }
            uictx.x = saved_x; uictx.w = saved_w;
        } else if (actor_studio_.active_tab == 1) {
            // === TAB 1: EVENT GRAPH — visual node canvas (26b_actor_graph_canvas.inl) ===
            draw_actor_graph_canvas(uictx, ui, input, cam, sc, lmb_dbl, x0, body_y, w0, body_h);
        } else if (actor_studio_.active_tab == 2) {
            // === TAB 2: PHYSICS & RAGDOLL ===
            uictx.y = body_y + 4.0f * sc;
            if (a.physics) {
                static const char* btypes[3] = {"Static", "Kinematic", "Dynamic"};
                if (uictx.button_at(x0, uictx.y, 170.0f * sc, 23.0f * sc,
                                    std::string("Body Type: ") + btypes[a.physics->body_type % 3],
                                    true, theme.domain_physics, theme.font_caption)) {
                    a.physics->body_type = static_cast<u8>((a.physics->body_type + 1u) % 3u); actor_studio_.dirty = true;
                }
                uictx.y += 30.0f * sc;
                actor_studio_.dirty |= uictx.property_slider(8520, "Mass", a.physics->mass, 0.0f, 250.0f, theme.domain_physics, "%.1f kg");
            }
            if (a.ragdoll) {
                uictx.y += 8.0f * sc;
                ui.text(x0, uictx.y, "ACTIVE RAGDOLL (Jolt 16-Part)", theme.font_caption * sc, col_amber);
                uictx.y += 20.0f * sc;
                if (uictx.button_at(x0, uictx.y, 180.0f * sc, 23.0f * sc,
                                    a.ragdoll->activate_on_death ? "Ragdoll on Death: ON" : "Ragdoll on Death: OFF",
                                    a.ragdoll->activate_on_death, col_amber, theme.font_caption)) {
                    a.ragdoll->activate_on_death = !a.ragdoll->activate_on_death; actor_studio_.dirty = true;
                }
                uictx.y += 28.0f * sc;
                actor_studio_.dirty |= uictx.property_slider(8521, "Muscle Strength", a.ragdoll->muscle_strength, 0.0f, 1.0f, col_amber, "%.2f");
                actor_studio_.dirty |= uictx.property_slider(8522, "Recover After", a.ragdoll->recover_after_sec, 0.0f, 15.0f, col_accent, "%.1f s");
            }
        } else if (actor_studio_.active_tab == 3 && a.animator) {
            // === TAB 3: CHARACTER (Animator component) ===
            uictx.y = body_y + 4.0f * sc;
            draw_actor_character_tab(uictx, ui, world, sc, x0, w0);
        } else if (actor_studio_.active_tab == 4) {
            // === TAB 4: AUDIO & VFX SLOTS ===
            uictx.y = body_y + 4.0f * sc;
            draw_actor_audio_slots(uictx, ui, input, cam, sc, x0, w0); // editable slots (26c_actor_studio_audio.inl)
            if (a.vfx) {
                uictx.y += 8.0f * sc;
                draw_actor_vfx_slots(uictx, ui, input, cam, sc, x0, w0); // editable VFX slots (26c_actor_studio_audio.inl)
            }
        } else if (actor_studio_.active_tab == 5 && a.ui_widget) {
            // === TAB 5: UI WIDGET ===
            uictx.y = body_y + 4.0f * sc;
            if (uictx.button_at(x0, uictx.y, 185.0f * sc, 23.0f * sc,
                                a.ui_widget->show_interact_prompt ? "3D [E] Prompt: ON" : "3D [E] Prompt: OFF",
                                a.ui_widget->show_interact_prompt, col_smart, theme.font_caption)) {
                a.ui_widget->show_interact_prompt = !a.ui_widget->show_interact_prompt; actor_studio_.dirty = true;
            }
            uictx.y += 28.0f * sc;
            if (uictx.button_at(x0, uictx.y, 185.0f * sc, 23.0f * sc,
                                a.ui_widget->show_health_bar ? "World HP Bar: ON" : "World HP Bar: OFF",
                                a.ui_widget->show_health_bar, col_amber, theme.font_caption)) {
                a.ui_widget->show_health_bar = !a.ui_widget->show_health_bar; actor_studio_.dirty = true;
            }
            uictx.y += 28.0f * sc;
            if (uictx.button_at(x0, uictx.y, 185.0f * sc, 23.0f * sc,
                                a.ui_widget->show_alert_badge ? "Alert Badge: ON" : "Alert Badge: OFF",
                                a.ui_widget->show_alert_badge, col_danger, theme.font_caption)) {
                a.ui_widget->show_alert_badge = !a.ui_widget->show_alert_badge; actor_studio_.dirty = true;
            }
            uictx.y += 32.0f * sc;
            ui.text(x0, uictx.text_y(uictx.y, 23.0f * sc, theme.font_caption * sc), "World Label", theme.font_caption * sc, col_text);
            if (uictx.text_input_box(8950u, x0 + 90.0f * sc, uictx.y, std::max(120.0f * sc, w0 - 90.0f * sc), 23.0f * sc,
                                     a.ui_widget->world_label, "text above the actor (empty = none)", input, focused_text_id,
                                     false, nullptr, ui_time_sec_)) {
                actor_studio_.dirty = true;
            }
            uictx.y += 34.0f * sc;
            ui.text(x0, uictx.y, "In the Graph: ShowWidget / HideWidget (hp, prompt, alert, label; empty = all), SetUiText (new label).",
                    theme.font_caption * sc, theme.muted_text);
            uictx.y += 18.0f * sc;
            ui.text(x0, uictx.y, "The HP bar appears once the actor is damaged; the alert badge while it is alerted.",
                    theme.font_caption * sc, theme.muted_text);
        } else if (actor_studio_.active_tab == 6 && a.ai) {
            // === TAB 6: AI & TACTICAL MARKUP ===
            uictx.y = body_y + 4.0f * sc;
            if (uictx.button_at(x0, uictx.y, 165.0f * sc, 23.0f * sc,
                                a.ai->cover_slot ? "AI Cover Slot: ON" : "AI Cover Slot: OFF",
                                a.ai->cover_slot, col_smart, theme.font_caption)) {
                a.ai->cover_slot = !a.ai->cover_slot; actor_studio_.dirty = true;
            }
            if (uictx.button_at(x0 + 173.0f * sc, uictx.y, 165.0f * sc, 23.0f * sc,
                                a.ai->vaultable ? "Vault Edge: ON" : "Vault Edge: OFF",
                                a.ai->vaultable, col_accent, theme.font_caption)) {
                a.ai->vaultable = !a.ai->vaultable; actor_studio_.dirty = true;
            }
            uictx.y += 30.0f * sc;
            if (a.ai->sensor_cone) {
                actor_studio_.dirty |= uictx.property_slider(8540, "Sensor Arc", a.ai->scan_arc_deg, 15.0f, 160.0f, col_danger, "%.0f deg");
                actor_studio_.dirty |= uictx.property_slider(8541, "Sensor Range", a.ai->scan_range, 4.0f, 35.0f, col_danger, "%.1f m");
            }
            if (a.ai->spawn_guard_on_play) draw_actor_guard_brain(uictx, ui, sc, x0, w0, *a.ai);
        }

        // Undo by value: whatever any widget above changed this frame becomes (or extends) one history step.
        if (uictx.lmb_press) actor_studio_.kb_focus = win_actor_studio_.contains(uictx.mx, uictx.my, sc);
        (void)actor_studio_.history.observe(serialize_actor_json(a), "Edit " + a.name);

        uictx.end_floating_window(win_actor_studio_);
    }
