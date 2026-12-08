    // ============================================================================
    // NOVA Timeline Animation Pro - bridge between the Studio and engine/anim (F-Curves, Actions, ...).
    // Included inside the Studio class body (before 09_private_state.inl). The core library knows nothing
    // about CraftEntity; this file registers accessors for it and drives evaluation / playback / keying.
    // ============================================================================

    // ---- Property accessors (owner = CraftEntity*) -------------------------------------------------
    static CraftEntity& anim_ent(void* o) noexcept { return *static_cast<CraftEntity*>(o); }
    static const CraftEntity& anim_ent(const void* o) noexcept { return *static_cast<const CraftEntity*>(o); }
    static f32 anim_vec_get(const Vec3& v, u8 i) noexcept { return i == 0 ? v.x : (i == 1 ? v.y : v.z); }
    static void anim_vec_set(Vec3& v, u8 i, f32 x) noexcept { (i == 0 ? v.x : (i == 1 ? v.y : v.z)) = x; }

    static f32 anim_get_loc(const void* o, u8 i) { return anim_vec_get(anim_ent(o).position, i); }
    static void anim_set_loc(void* o, u8 i, f32 x) { anim_vec_set(anim_ent(o).position, i, x); }
    // Rotation is stored in DEGREES (pitch, yaw, roll) in the entity but animated in RADIANS (Blender parity).
    static f32 anim_get_rot(const void* o, u8 i) { return math::radians(anim_vec_get(anim_ent(o).rotation_deg, i)); }
    static void anim_set_rot(void* o, u8 i, f32 x) { anim_vec_set(anim_ent(o).rotation_deg, i, math::degrees(x)); }
    static f32 anim_get_scl(const void* o, u8 i) { return anim_vec_get(anim_ent(o).scale, i); }
    static void anim_set_scl(void* o, u8 i, f32 x) { anim_vec_set(anim_ent(o).scale, i, x); }
    static f32 anim_get_vis(const void* o, u8) { return anim_ent(o).visible ? 1.0f : 0.0f; }
    static void anim_set_vis(void* o, u8, f32 x) { anim_ent(o).visible = x >= 0.5f; }
    static f32 anim_get_lcol(const void* o, u8 i) { return anim_vec_get(anim_ent(o).light->color, i); }
    static void anim_set_lcol(void* o, u8 i, f32 x) { anim_vec_set(anim_ent(o).light->color, i, x); }
    static f32 anim_get_lint(const void* o, u8) { return anim_ent(o).light->intensity; }
    static void anim_set_lint(void* o, u8, f32 x) { anim_ent(o).light->intensity = x; }
    static f32 anim_get_lrange(const void* o, u8) { return anim_ent(o).light->range; }
    static void anim_set_lrange(void* o, u8, f32 x) { anim_ent(o).light->range = x; }
    static f32 anim_get_lrad(const void* o, u8) { return anim_ent(o).light->radius; }
    static void anim_set_lrad(void* o, u8, f32 x) { anim_ent(o).light->radius = x; }
    static f32 anim_get_lin(const void* o, u8) { return anim_ent(o).light->inner_deg; }
    static void anim_set_lin(void* o, u8, f32 x) { anim_ent(o).light->inner_deg = x; }
    static f32 anim_get_lout(const void* o, u8) { return anim_ent(o).light->outer_deg; }
    static void anim_set_lout(void* o, u8, f32 x) { anim_ent(o).light->outer_deg = x; }
    static f32 anim_get_focal(const void* o, u8) { return anim_ent(o).camera->focal_mm; }
    static void anim_set_focal(void* o, u8, f32 x) { anim_ent(o).camera->focal_mm = x; }
    static f32 anim_get_aper(const void* o, u8) { return anim_ent(o).camera->aperture; }
    static void anim_set_aper(void* o, u8, f32 x) { anim_ent(o).camera->aperture = x; }
    static f32 anim_get_focus(const void* o, u8) { return anim_ent(o).camera->focus_dist; }
    static void anim_set_focus(void* o, u8, f32 x) { anim_ent(o).camera->focus_dist = x; }
    static f32 anim_get_uvo(const void* o, u8 i) { return i == 0 ? anim_ent(o).uv_offset.x : anim_ent(o).uv_offset.y; }
    static void anim_set_uvo(void* o, u8 i, f32 x) { (i == 0 ? anim_ent(o).uv_offset.x : anim_ent(o).uv_offset.y) = x; }
    static f32 anim_get_uvt(const void* o, u8 i) { return i == 0 ? anim_ent(o).uv_tile.x : anim_ent(o).uv_tile.y; }
    static void anim_set_uvt(void* o, u8 i, f32 x) { (i == 0 ? anim_ent(o).uv_tile.x : anim_ent(o).uv_tile.y) = x; }
    static f32 anim_get_uvr(const void* o, u8) { return math::radians(anim_ent(o).uv_rotation_deg); }
    static void anim_set_uvr(void* o, u8, f32 x) { anim_ent(o).uv_rotation_deg = math::degrees(x); }

    static void* anim_resolve_owner(void* ctx, u64 guid) {
        auto* self = static_cast<Studio*>(ctx);
        if (guid == 0) return nullptr;
        for (CraftEntity& e : self->entities) if (e.guid == guid) return &e;
        return nullptr;
    }

    // Registered property ids (indices into anim_reg_), filled by anim_init().
    struct AnimPropIds {
        u32 loc = 0, rot = 0, scl = 0, vis = 0;
        u32 lcol = 0, lint = 0, lrange = 0, lrad = 0, lin = 0, lout = 0;
        u32 focal = 0, aper = 0, focus = 0;
        u32 uvo = 0, uvt = 0, uvr = 0;
    };

    void anim_init() {
        if (anim_ready_) return;
        using nova::anim::PropDesc;
        using nova::anim::PropType;
        auto add = [&](const char* path, const char* label, const char* group, PropType t, u8 comps, bool angle,
                       bool discrete, f32 (*g)(const void*, u8), void (*s)(void*, u8, f32)) {
            PropDesc d;
            d.path = path; d.label = label; d.group = group; d.type = t; d.components = comps;
            d.is_angle = angle; d.discrete = discrete; d.get = g; d.set = s;
            return anim_reg_.add(std::move(d));
        };
        anim_ids_.loc = add("transform.location", "Location", "Object Transforms", PropType::Vec3, 3, false, false, anim_get_loc, anim_set_loc);
        anim_ids_.rot = add("transform.rotation_euler", "Rotation", "Object Transforms", PropType::Vec3, 3, true, false, anim_get_rot, anim_set_rot);
        anim_ids_.scl = add("transform.scale", "Scale", "Object Transforms", PropType::Vec3, 3, false, false, anim_get_scl, anim_set_scl);
        anim_ids_.vis = add("visibility", "Visibility", "Object", PropType::Bool, 1, false, true, anim_get_vis, anim_set_vis);
        anim_ids_.lcol = add("light.color", "Color", "Light", PropType::Color3, 3, false, false, anim_get_lcol, anim_set_lcol);
        anim_ids_.lint = add("light.intensity", "Intensity", "Light", PropType::Float, 1, false, false, anim_get_lint, anim_set_lint);
        anim_ids_.lrange = add("light.range", "Range", "Light", PropType::Float, 1, false, false, anim_get_lrange, anim_set_lrange);
        anim_ids_.lrad = add("light.radius", "Radius", "Light", PropType::Float, 1, false, false, anim_get_lrad, anim_set_lrad);
        anim_ids_.lin = add("light.spot_inner", "Spot Inner", "Light", PropType::Float, 1, false, false, anim_get_lin, anim_set_lin);
        anim_ids_.lout = add("light.spot_outer", "Spot Outer", "Light", PropType::Float, 1, false, false, anim_get_lout, anim_set_lout);
        anim_ids_.focal = add("camera.focal_mm", "Focal Length", "Camera", PropType::Float, 1, false, false, anim_get_focal, anim_set_focal);
        anim_ids_.aper = add("camera.aperture", "Aperture", "Camera", PropType::Float, 1, false, false, anim_get_aper, anim_set_aper);
        anim_ids_.focus = add("camera.focus_distance", "Focus Distance", "Camera", PropType::Float, 1, false, false, anim_get_focus, anim_set_focus);
        anim_ids_.uvo = add("uv.offset", "UV Offset", "Material", PropType::Float, 2, false, false, anim_get_uvo, anim_set_uvo);
        anim_ids_.uvt = add("uv.tile", "UV Tile", "Material", PropType::Float, 2, false, false, anim_get_uvt, anim_set_uvt);
        anim_ids_.uvr = add("uv.rotation", "UV Rotation", "Material", PropType::Float, 1, true, false, anim_get_uvr, anim_set_uvr);
        anim_ready_ = true;
    }

    // Properties offered when keying an entity ("Insert Keyframe" = the sensible set for its kind).
    [[nodiscard]] std::vector<u32> anim_props_for(const CraftEntity& e) const {
        std::vector<u32> p{anim_ids_.loc, anim_ids_.rot, anim_ids_.scl};
        if (e.kind == EntityKind::PointLight) {
            for (u32 id : {anim_ids_.lcol, anim_ids_.lint, anim_ids_.lrange, anim_ids_.lrad}) p.push_back(id);
            if (e.light->type == renderer::LightType::Spot) { p.push_back(anim_ids_.lin); p.push_back(anim_ids_.lout); }
        } else if (e.kind == EntityKind::CineCamera) {
            for (u32 id : {anim_ids_.focal, anim_ids_.aper, anim_ids_.focus}) p.push_back(id);
        }
        return p;
    }

    // ---- Time helpers --------------------------------------------------------------------------------
    [[nodiscard]] nova::anim::Frame anim_frame() const noexcept { return anim_lib_.time.current; }
    void anim_set_frame(nova::anim::Frame f) {
        auto& t = anim_lib_.time;
        const f64 lo = t.frame_start, hi = t.frame_end;
        f = std::clamp(std::round(f), std::min(lo, hi), std::max(lo, hi)); // scrubbing snaps to whole frames
        if (f != t.current) { t.current = f; anim_dirty_eval_ = true; }
    }
    [[nodiscard]] bool anim_has_animation() const noexcept { return !anim_lib_.actions.empty(); }

    // ---- Keying ----------------------------------------------------------------------------------------
    // Insert keys for every component of `props` on entity `e` at the current frame. Returns keys inserted.
    u32 anim_key_entity(CraftEntity& e, const std::vector<u32>& props) {
        anim_init();
        const u64 guid = ensure_entity_guid(e);
        u32 n = 0;
        for (u32 pid : props) {
            const auto* d = anim_reg_.get(pid);
            if (!d) continue;
            for (u8 c = 0; c < d->components; ++c)
                if (nova::anim::insert_key(anim_lib_, anim_reg_, guid, e.name, &e, pid, c, anim_frame())) ++n;
        }
        if (n) { ++anim_lib_.revision; scene_dirty = true; }
        return n;
    }
    u32 anim_unkey_entity(CraftEntity& e, const std::vector<u32>& props) {
        u32 n = 0;
        for (u32 pid : props) {
            const auto* d = anim_reg_.get(pid);
            if (!d) continue;
            for (u8 c = 0; c < d->components; ++c)
                if (nova::anim::delete_key(anim_lib_, e.guid, pid, c, anim_frame())) ++n;
        }
        if (n) { ++anim_lib_.revision; scene_dirty = true; anim_dirty_eval_ = true; }
        return n;
    }
    // Keys the whole selection (K). Returns total keys inserted.
    u32 anim_key_selection() {
        push_undo("Insert Keyframe");
        u32 n = 0, objs = 0;
        for (int i = 0; i < static_cast<int>(entities.size()); ++i) {
            if (!is_entity_selected(i)) continue;
            CraftEntity& e = entities[static_cast<usize>(i)];
            if (e.locked) continue;
            const u32 k = anim_key_entity(e, anim_props_for(e));
            if (k) { n += k; ++objs; }
        }
        if (n) toast(std::format("Keyframe inserted: {} object(s) @ frame {:g}", objs, anim_frame()));
        return n;
    }
    u32 anim_unkey_selection() {
        push_undo("Delete Keyframe");
        u32 n = 0;
        for (int i = 0; i < static_cast<int>(entities.size()); ++i) {
            if (!is_entity_selected(i)) continue;
            CraftEntity& e = entities[static_cast<usize>(i)];
            n += anim_unkey_entity(e, anim_props_for(e));
        }
        if (n) toast(std::format("Keyframe deleted @ frame {:g}", anim_frame()));
        return n;
    }

    // Nearest key frame strictly before / after the playhead among the selected entities' curves (or all curves).
    [[nodiscard]] bool anim_neighbour_key(bool forward, nova::anim::Frame& out) const {
        const nova::anim::Frame cur = anim_frame();
        bool found = false;
        nova::anim::Frame best = 0.0;
        for (const auto& b : anim_lib_.bindings) {
            if (b.mute) continue;
            const auto* act = anim_lib_.find_action(b.action_id);
            if (!act) continue;
            bool owner_sel = false;
            for (int i = 0; i < static_cast<int>(entities.size()); ++i)
                if (entities[static_cast<usize>(i)].guid == b.owner_guid && is_entity_selected(i)) { owner_sel = true; break; }
            if (!owner_sel && selected >= 0) continue;
            for (const auto& c : act->curves)
                for (const auto& k : c.keys) {
                    const nova::anim::Frame f = k.co.x;
                    if (forward ? f > cur + 1e-3 : f < cur - 1e-3) {
                        if (!found || (forward ? f < best : f > best)) { best = f; found = true; }
                    }
                }
        }
        out = best;
        return found;
    }

    // ---- Evaluation / playback -------------------------------------------------------------------------
    // Call once per frame (main loop, next to tick_chrono_glide). Returns true when entities changed.
    bool tick_animation(f32 dt, renderer::WorldRenderer& world) {
        NOVA_CPU_SCOPE("animation");
        anim_init();
        auto& t = anim_lib_.time;
        bool eval_now = anim_dirty_eval_ || anim_last_revision_ != anim_lib_.revision;
        if (anim_playing_ && t.fps > 0.0f) {
            const f64 lo = t.use_preview ? t.preview_start : t.frame_start;
            const f64 hi = t.use_preview ? t.preview_end : t.frame_end;
            anim_play_accum_ += static_cast<f64>(dt) * static_cast<f64>(t.fps) * static_cast<f64>(t.playback_speed);
            const f64 whole = std::floor(anim_play_accum_);
            if (whole >= 1.0) {
                anim_play_accum_ -= whole;
                f64 next = t.current + whole;
                if (next > hi) {
                    if (anim_loop_) next = lo + std::fmod(next - lo, std::max(1.0, hi - lo + 1.0));
                    else { next = hi; anim_playing_ = false; }
                }
                t.current = next;
                eval_now = true;
            }
        }
        if (!anim_has_animation() && !anim_auto_key_) { anim_last_revision_ = anim_lib_.revision; anim_dirty_eval_ = false; return false; }

        // Auto-Key: the user moved something while stopped -> key it (Blender behaviour), then re-evaluate nothing.
        if (anim_auto_key_ && workspace_mode_ == 2 && !anim_playing_ && !eval_now) anim_autokey_pass();

        bool changed = false;
        if (eval_now && anim_has_animation()) {
            const nova::anim::OwnerResolver res{this, &Studio::anim_resolve_owner};
            const auto st = nova::anim::evaluate(anim_lib_, anim_reg_, t.current, res);
            changed = st.written > 0;
            anim_snap_.clear(); // evaluated values are the new baseline for Auto-Key change detection
            anim_last_revision_ = anim_lib_.revision;
            anim_dirty_eval_ = false;
            if (changed) {
                world.invalidate_shadows();
                world.invalidate_contact_ao();
            }
        }
        return changed;
    }

    // Auto-Key: compare the selected entities' transform with the baseline taken at the last evaluation.
    void anim_autokey_pass() {
        for (int i = 0; i < static_cast<int>(entities.size()); ++i) {
            if (!is_entity_selected(i)) continue;
            CraftEntity& e = entities[static_cast<usize>(i)];
            if (e.locked || e.guid == 0) { if (e.guid == 0) ensure_entity_guid(e); continue; }
            const std::array<f32, 9> cur{e.position.x, e.position.y, e.position.z, e.rotation_deg.x, e.rotation_deg.y,
                                         e.rotation_deg.z, e.scale.x, e.scale.y, e.scale.z};
            auto it = anim_snap_.find(e.guid);
            if (it == anim_snap_.end()) { anim_snap_[e.guid] = cur; continue; }
            if (it->second == cur) continue;
            std::vector<u32> props;
            if (std::equal(cur.begin(), cur.begin() + 3, it->second.begin()) == false) props.push_back(anim_ids_.loc);
            if (std::equal(cur.begin() + 3, cur.begin() + 6, it->second.begin() + 3) == false) props.push_back(anim_ids_.rot);
            if (std::equal(cur.begin() + 6, cur.end(), it->second.begin() + 6) == false) props.push_back(anim_ids_.scl);
            // First key of a property away from the start frame: also key the value it had BEFORE this edit at the
            // start frame, so playback actually moves from the original pose to the new one.
            if (anim_frame() > anim_lib_.time.frame_start + 0.5) {
                CraftEntity base = e;
                base.position = {it->second[0], it->second[1], it->second[2]};
                base.rotation_deg = {it->second[3], it->second[4], it->second[5]};
                base.scale = {it->second[6], it->second[7], it->second[8]};
                const auto* bnd = anim_lib_.find_binding(e.guid);
                const auto* act = bnd ? anim_lib_.find_action(bnd->action_id) : nullptr;
                for (u32 pid : props) {
                    if (act && act->find(pid, 0) != nullptr) continue;
                    const auto* d = anim_reg_.get(pid);
                    if (!d) continue;
                    for (u8 c = 0; c < d->components; ++c)
                        nova::anim::insert_key(anim_lib_, anim_reg_, e.guid, e.name, &base, pid, c, anim_lib_.time.frame_start);
                }
            }
            if (anim_key_entity(e, props) > 0) anim_last_revision_ = anim_lib_.revision; // our own edit: no re-eval
            it->second = cur;
        }
    }

    // ---- Markers -----------------------------------------------------------------------------------------
    void anim_add_marker() {
        const nova::anim::Frame f = anim_frame();
        for (auto& m : anim_lib_.markers) if (std::abs(m.frame - f) < 0.5) return;
        nova::anim::Marker m;
        m.frame = f;
        m.name = std::format("F_{:g}", f);
        if (selected >= 0 && selected < static_cast<int>(entities.size()) &&
            entities[static_cast<usize>(selected)].kind == EntityKind::CineCamera) {
            m.camera_guid = ensure_entity_guid(entities[static_cast<usize>(selected)]);
            m.name = entities[static_cast<usize>(selected)].name;
        }
        anim_lib_.markers.push_back(std::move(m));
        std::sort(anim_lib_.markers.begin(), anim_lib_.markers.end(),
                  [](const auto& a, const auto& b) { return a.frame < b.frame; });
        ++anim_lib_.revision;
        scene_dirty = true;
    }

    // ---- Scene save / load -----------------------------------------------------------------------------
    // Writes the "animation" block (after the entities array). Empty libraries write nothing.
    [[nodiscard]] std::string anim_save_block() {
        anim_init();
        if (anim_lib_.empty()) return {};
        return nova::anim::to_json(anim_lib_, anim_reg_);
    }
    // Restores animation from the raw text of a .nova.json scene (older scenes simply have no block).
    void anim_load_block(std::string_view scene_text) {
        anim_init();
        anim_lib_.clear();
        anim_playing_ = false;
        anim_snap_.clear();
        const std::string_view blk = nova::anim::extract_animation_block(scene_text);
        if (!blk.empty() && !nova::anim::from_json(blk, anim_lib_, anim_reg_)) {
            anim_lib_.clear();
            toast("Animation block in scene is corrupt - ignored");
        }
        anim_dirty_eval_ = true;
        anim_last_revision_ = anim_lib_.revision;
    }

    // ---- Keyboard ----------------------------------------------------------------------------------------
    // Called from update_and_draw when typing is not in progress. `anim_ws` = Animation workspace is active.
    void anim_handle_hotkeys(const platform::Input& input, bool ctrl, bool shift, bool alt, bool anim_ws) {
        using platform::Key;
        if (input.was_pressed(Key::K) && !ctrl) {
            if (alt) anim_unkey_selection();
            else anim_key_selection();
        }
        if (!anim_ws) return;
        if (input.was_pressed(Key::Space) && !ctrl) { anim_playing_ = !anim_playing_; anim_play_accum_ = 0.0; }
        if (input.was_pressed(Key::Escape) && anim_playing_) anim_playing_ = false;
        const bool step_l = input.was_pressed_or_repeat(Key::Left), step_r = input.was_pressed_or_repeat(Key::Right);
        if (shift && input.was_pressed(Key::Left)) anim_set_frame(anim_lib_.time.frame_start);
        else if (shift && input.was_pressed(Key::Right)) anim_set_frame(anim_lib_.time.frame_end);
        else if (step_l && !ctrl) anim_set_frame(anim_frame() - 1.0);
        else if (step_r && !ctrl) anim_set_frame(anim_frame() + 1.0);
        nova::anim::Frame k = 0;
        if (input.was_pressed(Key::Up) && anim_neighbour_key(true, k)) anim_set_frame(k);
        if (input.was_pressed(Key::Down) && anim_neighbour_key(false, k)) anim_set_frame(k);
        if (input.was_pressed(Key::M) && !ctrl) anim_add_marker();
        if (input.was_pressed(Key::Home)) anim_set_frame(anim_lib_.time.frame_start);
    }
