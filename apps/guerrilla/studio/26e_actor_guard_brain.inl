    // ============================================================================
    // Phase G: Enemy Guard brain, shown in Actor Studio's AI & Tactical tab.
    // Left: perception and combat. Right: patrol (Wander / Path / Stand), flee, and the AI events its graph gets.
    // Patrol path points are drawn in the level (Inspector > Enemy Guard > Draw Patrol Path).
    // ============================================================================
    void draw_actor_guard_brain(renderer::UiCtx& uictx, renderer::UiOverlay& ui, f32 sc, f32 x0, f32 w0,
                                gameplay::actor::AiComponent& ai) {
        using gameplay::actor::AiPatrolMode;
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col_sense{0.36f, 0.72f, 1.0f, 1.0f};
        const Vec4 col_fight{1.0f, 0.38f, 0.32f, 1.0f};
        const Vec4 col_patrol{0.40f, 0.90f, 0.55f, 1.0f};
        const Vec4 col_flee{1.0f, 0.74f, 0.25f, 1.0f};
        gameplay::actor::AiBrainSettings& b = ai.brain;
        bool& dirty = actor_studio_.dirty;

        const f32 saved_x = uictx.x;
        const f32 saved_w = uictx.w;
        const f32 gap = 14.0f * sc;
        const f32 col_w = std::max(160.0f * sc, (w0 - gap) * 0.5f);
        const f32 top = uictx.y + 6.0f * sc;
        ui.rect(x0, top - 4.0f * sc, w0, 1.0f * sc, theme.border);

        // ---- left column: perception + combat
        uictx.x = x0;
        uictx.w = col_w;
        uictx.y = top;
        ui.text(x0, uictx.y, "GUARD PERCEPTION", theme.font_caption * sc, col_sense);
        uictx.y += 18.0f * sc;
        dirty |= uictx.property_slider(8542, "Vision Range", b.vision_range, 5.0f, 80.0f, col_sense, "%.0f m");
        dirty |= uictx.property_slider(8543, "Field of View", b.vision_fov_deg, 30.0f, 360.0f, col_sense, "%.0f deg");
        dirty |= uictx.property_slider(8544, "Hearing", b.hearing_radius, 0.0f, 80.0f, col_sense, "%.0f m");
        dirty |= uictx.property_slider(8545, "Reaction", b.reaction_time, 0.0f, 2.5f, col_sense, "%.2f s");
        dirty |= uictx.property_slider(8546, "Memory", b.memory_time, 0.5f, 15.0f, col_sense, "%.1f s");
        uictx.y += 4.0f * sc;
        ui.text(x0, uictx.y, "COMBAT", theme.font_caption * sc, col_fight);
        uictx.y += 18.0f * sc;
        dirty |= uictx.property_slider(8547, "Health", b.health, 10.0f, 600.0f, col_fight, "%.0f HP");
        dirty |= uictx.property_slider(8548, "Damage / Shot", b.damage, 1.0f, 60.0f, col_fight, "%.0f");
        dirty |= uictx.property_slider(8549, "Fire Range", b.fire_range, 5.0f, 80.0f, col_fight, "%.0f m");
        dirty |= uictx.property_slider(8550, "Spread (lower = deadlier)", b.accuracy_deg, 0.2f, 8.0f, col_fight, "%.1f deg");
        dirty |= uictx.property_slider(8551, "Search Time", b.search_time, 0.0f, 30.0f, col_fight, "%.0f s");
        const f32 left_end = uictx.y;

        // ---- right column: behaviour
        const f32 rx = x0 + col_w + gap;
        const f32 rw = std::max(160.0f * sc, w0 - col_w - gap);
        uictx.x = rx;
        uictx.w = rw;
        uictx.y = top;
        ui.text(rx, uictx.y, "PATROL (calm behaviour)", theme.font_caption * sc, col_patrol);
        uictx.y += 18.0f * sc;
        const int cur_mode = static_cast<int>(b.patrol_mode);
        const int pick = uictx.segmented_row({"Wander", "Path", "Stand"}, cur_mode, col_patrol);
        if (pick >= 0 && pick != cur_mode) {
            b.patrol_mode = static_cast<AiPatrolMode>(pick);
            dirty = true;
        }
        if (b.patrol_mode == AiPatrolMode::Wander) {
            dirty |= uictx.property_slider(8552, "Wander Radius", b.patrol_radius, 1.0f, 60.0f, col_patrol, "%.0f m");
            ui.text(rx, uictx.y, "Walks to random spots around where it is placed.", theme.font_caption * sc, theme.muted_text);
            uictx.y += 18.0f * sc;
        } else if (b.patrol_mode == AiPatrolMode::Path) {
            dirty |= uictx.property_slider(8553, "Wait at Point", b.patrol_wait, 0.0f, 15.0f, col_patrol, "%.1f s");
            dirty |= uictx.toggle_row(b.patrol_loop ? "Loop (back to the first point)" : "Back and forth", b.patrol_loop, col_patrol);
            const std::string info = b.patrol_points.empty()
                ? std::string("No points yet: it will wander until you draw a path.")
                : std::format("{} point{} (offsets from the guard).", b.patrol_points.size(), b.patrol_points.size() == 1u ? "" : "s");
            ui.text(rx, uictx.y, info, theme.font_caption * sc, b.patrol_points.empty() ? col_flee : theme.text);
            uictx.y += 16.0f * sc;
            ui.text(rx, uictx.y, "Draw: select the guard in the level > Inspector > Draw Patrol Path.", theme.font_caption * sc,
                    theme.muted_text);
            uictx.y += 18.0f * sc;
            if (!b.patrol_points.empty() &&
                uictx.button_at(rx, uictx.y, 120.0f * sc, 22.0f * sc, "Clear Points", false, col_flee, theme.font_caption)) {
                b.patrol_points.clear();
                dirty = true;
            }
            if (!b.patrol_points.empty()) uictx.y += 28.0f * sc;
        } else {
            ui.text(rx, uictx.y, "Holds its post and scans around the way it faces.", theme.font_caption * sc, theme.muted_text);
            uictx.y += 18.0f * sc;
        }
        uictx.y += 4.0f * sc;
        ui.text(rx, uictx.y, "FLEE", theme.font_caption * sc, col_flee);
        uictx.y += 18.0f * sc;
        dirty |= uictx.toggle_row("Run away when badly hurt", b.flee, col_flee);
        if (b.flee) {
            f32 pct = b.flee_health * 100.0f;
            if (uictx.property_slider(8554, "Flee Below", pct, 5.0f, 90.0f, col_flee, "%.0f%% HP")) {
                b.flee_health = pct / 100.0f;
                dirty = true;
            }
        }
        uictx.y += 4.0f * sc;
        ui.text(rx, uictx.y, "EVENTS IN THIS ACTOR'S GRAPH", theme.font_caption * sc, theme.text);
        uictx.y += 17.0f * sc;
        static constexpr const char* kLines[] = {
            "OnSpotted - saw the player (value = distance)",
            "OnAlert - heard a shot, goes to look",
            "OnStateEnter - tag Patrol / Investigate / Combat / Search / Flee / Dead",
            "OnDamaged - tag body / head / melee (value = damage)",
            "OnDeath - its guard died",
        };
        for (const char* line : kLines) {
            ui.text(rx, uictx.y, line, theme.font_caption * sc, theme.muted_text);
            uictx.y += 15.0f * sc;
        }

        uictx.y = std::max(uictx.y, left_end);
        uictx.x = saved_x;
        uictx.w = saved_w;
    }

    // ---- Phase G: patrol path drawing in the level ----
    // While drawing: left-click the ground adds a point, Backspace removes the last, Enter / Esc finishes.
    // The selected Enemy Guard's path is always previewed. Points are stored as offsets from the guard.
    u64 patrol_draw_guid_ = 0;

    void begin_patrol_draw(CraftEntity& g) {
        if (g.smart->ai_brain.patrol_mode != gameplay::actor::AiPatrolMode::Path) {
            push_undo("Patrol Mode: Path");
            g.smart->ai_brain.patrol_mode = gameplay::actor::AiPatrolMode::Path;
        }
        if (dock_tab_isolated_) exit_dock_tab_isolate(true);
        if (active_dock_tab_ >= 0 && !dock_split_mode_) active_dock_tab_ = -1;
        if (physics_world_dirty_ || (rigid_world_.bodies().empty() && !entities.empty())) {
            rebuild_rigid_body_world();
            physics_world_dirty_ = false;
        }
        patrol_draw_guid_ = g.guid;
        toast("Draw Patrol Path: click the ground to add points, Backspace removes the last, Enter finishes");
    }

    // Ground under the cursor: physics geometry first, then the terrain / ground plane (same as the rigid brush).
    bool patrol_ground_hit(const Vec3& ro, const Vec3& rd, Vec3& out) {
        if (physics_world_dirty_) {
            rebuild_rigid_body_world();
            physics_world_dirty_ = false;
        }
        if (!rigid_world_.bodies().empty()) {
            if (const auto hit = rigid_world_.raycast(ro, rd, 400.0f, physics::kLayerStatic | physics::kLayerDynamic, true)) {
                out = hit->point;
                return true;
            }
        }
        if (std::abs(rd.y) < 1e-4f) return false;
        const f32 plane_y = has_terrain_ground() ? ground_height_at(ro.x, ro.z) : 0.0f;
        const f32 t = (plane_y - ro.y) / rd.y;
        if (t <= 0.1f || t > 400.0f) return false;
        out = ro + rd * t;
        if (has_terrain_ground()) out.y = ground_height_at(out.x, out.z);
        return true;
    }

    // Returns true when it used the click (so entity picking and gizmos ignore it).
    template <typename ProjectFn, typename RayFn>
    bool draw_guard_patrol_viewport(renderer::UiOverlay& ui, const platform::Input& input, f32 m_x, f32 m_y, f32 m_w,
                                    f32 m_h, f32 mx, f32 my, bool lmb_press, f32 sc, ProjectFn&& project_3d,
                                    RayFn&& screen_ray) {
        using gameplay::actor::AiPatrolMode;
        int gi = selected;
        if (patrol_draw_guid_ != 0u) {
            gi = find_entity_by_guid(patrol_draw_guid_);
            if (gi < 0) {
                patrol_draw_guid_ = 0;
                return false;
            }
        }
        if (gi < 0 || gi >= static_cast<int>(entities.size())) return false;
        CraftEntity& g = entities[static_cast<usize>(gi)];
        if (!g.smart->enabled || g.smart->role != SmartActorRole::EnemyGuard) {
            patrol_draw_guid_ = 0;
            return false;
        }
        auto& b = g.smart->ai_brain;
        const bool drawing = patrol_draw_guid_ == g.guid;
        if (!drawing && (b.patrol_mode != AiPatrolMode::Path || b.patrol_points.empty())) return false;

        const Vec4 col_line = drawing ? Vec4{0.40f, 1.0f, 0.55f, 0.95f} : Vec4{0.40f, 0.90f, 0.55f, 0.60f};
        const Vec4 col_dim{0.40f, 0.90f, 0.55f, 0.35f};
        const Vec4 col_txt = renderer::kNovaStudioTheme.text;
        const Vec3 lift{0.0f, 0.12f, 0.0f};
        Vec2 prev{};
        bool has_prev = false;
        Vec2 first{};
        bool has_first = false;
        if (Vec2 gp{}; project_3d(g.position + lift, gp) && !b.patrol_points.empty()) {
            Vec2 p0{};
            if (project_3d(g.position + b.patrol_points[0] + lift, p0)) ui.line(gp.x, gp.y, p0.x, p0.y, 1.0f * sc, col_dim);
        }
        for (usize i = 0; i < b.patrol_points.size(); ++i) {
            Vec2 px{};
            if (!project_3d(g.position + b.patrol_points[i] + lift, px)) {
                has_prev = false;
                continue;
            }
            if (has_prev) ui.line(prev.x, prev.y, px.x, px.y, 2.0f * sc, col_line);
            ui.circle_filled(px.x, px.y, 7.0f * sc, col_line);
            const std::string num = std::to_string(i + 1u);
            const f32 fs = 10.0f * sc;
            ui.text(px.x - ui.measure_text(num, fs) * 0.5f, px.y - fs * 0.62f, num, fs, Vec4{0.05f, 0.08f, 0.06f, 1.0f});
            if (!has_first && i == 0u) {
                first = px;
                has_first = true;
            }
            prev = px;
            has_prev = true;
        }
        if (b.patrol_loop && has_first && has_prev && b.patrol_points.size() > 2u) {
            ui.line(prev.x, prev.y, first.x, first.y, 1.0f * sc, col_dim);
        }
        if (!drawing) return false;

        // Banner
        const std::string banner = std::format("Patrol path for {}: {} point{}  |  Click ground: add  |  Backspace: undo  |  Enter / Esc: done",
                                               g.name, b.patrol_points.size(), b.patrol_points.size() == 1u ? "" : "s");
        const f32 bfs = 12.0f * sc;
        const f32 bw = ui.measure_text(banner, bfs) + 20.0f * sc;
        ui.rect_rounded(m_x + (m_w - bw) * 0.5f, m_y + 10.0f * sc, bw, 24.0f * sc, 6.0f * sc,
                        renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.92f), col_line, 1.0f * sc);
        ui.text(m_x + (m_w - bw) * 0.5f + 10.0f * sc, m_y + 16.0f * sc, banner, bfs, col_txt);

        if (focused_text_id == 0u) {
            if (input.was_pressed(platform::Key::Enter) || input.was_pressed(platform::Key::Escape)) {
                patrol_draw_guid_ = 0;
                toast(std::format("Patrol path: {} points", b.patrol_points.size()));
                return false;
            }
            if (input.was_pressed(platform::Key::Backspace) && !b.patrol_points.empty()) {
                push_undo("Remove Patrol Point");
                b.patrol_points.pop_back();
            }
        }
        const bool inside = mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h;
        if (!inside || pointer_over_ui_) return false;
        Vec3 ro{}, rd{};
        screen_ray(mx, my, ro, rd);
        Vec3 hit{};
        if (!patrol_ground_hit(ro, rd, hit)) return false;
        Vec2 hp{};
        if (project_3d(hit + lift, hp)) {
            if (has_prev) ui.line(prev.x, prev.y, hp.x, hp.y, 1.0f * sc, col_dim);
            ui.circle_filled(hp.x, hp.y, 5.0f * sc, col_dim);
        }
        if (!lmb_press) return false;
        if (b.patrol_points.size() >= gameplay::actor::kMaxPatrolPoints) {
            toast(std::format("Patrol path: at most {} points", gameplay::actor::kMaxPatrolPoints));
            return true;
        }
        push_undo("Add Patrol Point");
        b.patrol_points.push_back(hit - g.position);
        return true;
    }
