    bool write_project_manifest() {
        if (current_project_manifest.empty() || current_project_root.empty()) return false;
        std::error_code ec;
        std::filesystem::create_directories(current_project_root / "Scenes", ec);
        if (ec) return false;
        std::filesystem::create_directories(current_project_root / "Assets", ec);
        if (ec) return false;
        std::ostringstream f;
        std::string escaped_name;
        escaped_name.reserve(current_project_name.size());
        for (char ch : current_project_name) {
            if (ch == '\\' || ch == '\"') escaped_name.push_back('\\');
            if (ch != '\r' && ch != '\n') escaped_name.push_back(ch);
        }
        f << "{\n"
          << "  \"engine\": \"NOVA PRISM\",\n"
          << "  \"project_version\": 1,\n"
          << "  \"name\": \"" << escaped_name << "\",\n"
          << "  \"startup_scene\": \"" << project_startup_scene_ << "\"\n"
          << "}\n";
        return core::write_file_atomic(current_project_manifest, f.str()).has_value();
    }

    bool create_project(const std::filesystem::path& manifest, bool village_template,
                        renderer::WorldRenderer& world) {
        if (manifest.empty()) return false;
        const auto location = normalize_new_project_location(manifest);
        if (!project_folder_is_empty_or_missing(location.first)) {
            toast("Project folder already contains files; choose another name");
            return false;
        }
        current_project_manifest = location.second;
        current_project_root = location.first;
        current_project_name = current_project_root.filename().string();
        if (current_project_name.empty()) current_project_name = "NOVA Project";
        project_startup_scene_ = "Scenes/Main.nscene";
        project_asset_cache_.clear();
        std::error_code ec;
        std::filesystem::create_directories(current_project_root, ec);
        if (ec || !write_project_manifest()) {
            toast("Could not create project folder or manifest");
            project_active = false;
            current_project_manifest.clear();
            current_project_root.clear();
            current_project_name.clear();
            return false;
        }
        project_active = true;
        if (village_template) load_village_scene(world);
        else create_new_scene(world, false);
        current_scene_path = current_project_root / "Scenes" / "Main.nscene";
        project_hub = false;
        scene_dirty = true;
        if (!save_scene_json(current_scene_path)) {
            project_hub = true;
            return false;
        }
        remember_project(current_project_manifest);
        bind_vfs_to_project();
        toast(std::format("Created project: {}", current_project_name));
        return true;
    }

    bool open_project(const std::filesystem::path& manifest, renderer::WorldRenderer& world) {
        if (manifest.empty()) return false;
        std::ifstream f(manifest, std::ios::binary);
        if (!f) {
            toast("Could not open project file");
            return false;
        }
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string data = ss.str();
        auto json_string = [&](std::string_view key) {
            const std::string pat = std::format("\"{}\":", key);
            const usize key_pos = data.find(pat);
            if (key_pos == std::string::npos) return std::string{};
            const usize q0 = data.find('"', key_pos + pat.size());
            if (q0 == std::string::npos) return std::string{};
            const usize q1 = data.find('"', q0 + 1);
            if (q1 == std::string::npos) return std::string{};
            return data.substr(q0 + 1, q1 - q0 - 1);
        };
        const auto candidate_manifest = manifest;
        auto candidate_root = manifest.parent_path();
        if (candidate_root.empty()) candidate_root = std::filesystem::current_path();
        std::string candidate_name = json_string("name");
        if (candidate_name.empty()) candidate_name = candidate_root.filename().string();
        std::string startup = json_string("startup_scene");
        if (startup.empty()) startup = "Scenes/Main.nscene";
        const std::string candidate_startup = startup;
        const std::filesystem::path rel(startup);
        if (rel.is_absolute()) {
            toast("Project startup scene must be inside its folder");
            return false;
        }
        for (const auto& part : rel) {
            if (part == "..") {
                toast("Project startup scene path is invalid");
                return false;
            }
        }
        auto scene = (candidate_root / rel).lexically_normal();
        std::error_code ec;
        if (!std::filesystem::exists(scene, ec) && std::filesystem::exists(nscene_path_for(scene), ec)) {
            scene = nscene_path_for(scene); // project still lists the old .nova.json name
        }
        if (!std::filesystem::exists(scene, ec)) {
            toast("Project scene is missing");
            return false;
        }
        const auto old_manifest = current_project_manifest;
        const auto old_root = current_project_root;
        const auto old_name = current_project_name;
        const auto old_startup = project_startup_scene_;
        const bool old_active = project_active;
        auto old_cache = std::move(project_asset_cache_);
        current_project_manifest = candidate_manifest;
        current_project_root = candidate_root;
        current_project_name = std::move(candidate_name);
        project_startup_scene_ = candidate_startup;
        project_asset_cache_.clear();
        project_active = true;
        if (!load_scene_json(scene, world)) {
            current_project_manifest = old_manifest;
            current_project_root = old_root;
            current_project_name = old_name;
            project_startup_scene_ = old_startup;
            project_active = old_active;
            project_asset_cache_ = std::move(old_cache);
            return false;
        }
        project_hub = false;
        scene_dirty = false;
        remember_project(current_project_manifest);
        bind_vfs_to_project();
        toast(std::format("Opened project: {}", current_project_name));
        return true;
    }

    bool import_legacy_scene(const std::filesystem::path& scene, const std::filesystem::path& manifest,
                             renderer::WorldRenderer& world) {
        if (scene.empty() || manifest.empty()) return false;
        const auto location = normalize_new_project_location(manifest);
        if (!project_folder_is_empty_or_missing(location.first)) {
            toast("Project folder already contains files; choose another name");
            return false;
        }
        current_project_manifest = location.second;
        current_project_root = location.first;
        current_project_name = current_project_root.filename().string();
        project_startup_scene_ = "Scenes/Main.nscene";
        project_asset_cache_.clear();
        if (!write_project_manifest()) {
            project_active = false;
            toast("Could not create project for imported scene");
            return false;
        }
        project_active = true;
        if (!load_scene_json(scene, world)) { project_active = false; return false; }
        current_scene_path = current_project_root / "Scenes" / "Main.nscene";
        project_hub = false;
        remember_project(current_project_manifest);
        conversion_pending_save_ = loading_scene_;
        scene_dirty = true;
        if (!loading_scene_) {
            const bool saved = save_scene_json(current_scene_path);
            if (saved) toast("Imported old scene into a new project");
            return saved;
        }
        toast("Copying scene assets into the project...");
        return true;
    }

    // .nscene = the engine's own crash-safe binary scene container (see scene_container.hpp).
    // Old *.nova.json scenes still open; saving them writes a sibling .nscene and the project follows it.
    [[nodiscard]] static std::string path_utf8(const std::filesystem::path& p) noexcept {
        const auto u8 = p.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    }
    [[nodiscard]] static std::string path_generic_utf8(const std::filesystem::path& p) noexcept {
        const auto u8 = p.generic_u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    }
    [[nodiscard]] static std::string filename_utf8(const std::filesystem::path& p) noexcept {
        return path_utf8(p.filename());
    }
    [[nodiscard]] bool consume_input_reset_request() noexcept {
        const bool v = input_reset_requested_ || g_os_dialog_completed;
        input_reset_requested_ = false;
        if (g_os_dialog_completed) {
            g_os_dialog_completed = false;
            on_os_dialog_closed();
            input_reset_requested_ = false;
        }
        return v;
    }
    void on_os_dialog_closed() noexcept {
        // Win32 modal file dialogs swallow WM_KEYUP / WM_LBUTTONUP (leaving Ctrl/S/LMB stuck down in SDL3!).
        // Reset input and transient viewport drag/menu states immediately so the editor never breaks after Save/Open!
        input_reset_requested_ = true;
        active_gizmo_axis_ = -1;
        modal_transform_active_ = false;
        modal_transform_req_start_ = false;
        vp_box_pending_ = false;
        vp_box_active_ = false;
        show_file_menu_ = false;
        show_add_menu_ = false;
        cb_ctx_menu_open_ = false;
        dragging_prefab_ = -1;
        ortho_drag_pane_ = -1;
    }
    [[nodiscard]] static std::filesystem::path nscene_path_for(const std::filesystem::path& p) {
        if (p.empty()) return {};
#ifdef _WIN32
        std::wstring fn = p.filename().wstring();
        if (fn.ends_with(L".nscene")) return p;
        if (fn.ends_with(L".nova.json")) fn.resize(fn.size() - 10);
        else if (fn.ends_with(L".json")) fn.resize(fn.size() - 5);
        return p.parent_path() / (fn + L".nscene");
#else
        std::string fn = p.filename().string();
        if (fn.ends_with(".nscene")) return p;
        if (fn.ends_with(".nova.json")) fn.resize(fn.size() - 10);
        else if (fn.ends_with(".json")) fn.resize(fn.size() - 5);
        return p.parent_path() / (fn + ".nscene");
#endif
    }
    // ---- Binary key/value field lists (.nscene ENTX / SETX). ONE list per type serves save AND load:
    // to persist a new field, add one io("key", field) line here. Never rename a key (old scenes use it).
    template <class IO> static void kv_entity(IO& io, CraftEntity& e) {
        io("tag", e.tag); io("layer", e.layer);
        io("pos", e.position); io("rot", e.rotation_deg); io("scale", e.scale);
        io("visible", e.visible); io("locked", e.locked); io("scale_link", e.scale_uniform);
        io("slice_mask", e.vgeo_slice_mask); io("col_slice_mask", e.vgeo_collision_mask);
        io("uv_tile", e.uv_tile); io("uv_offset", e.uv_offset); io("uv_rot", e.uv_rotation_deg);
        io("pom", e.pom_depth); io("world_lock_uv", e.world_lock_uv); io("two_sided", e.two_sided);
        io("casts_shadow", e.casts_shadow); io("native_inv", e.native_scale_inv);
        io("material", e.material_path); io("group", e.group_id);
        if constexpr (requires { io.w; }) {
            if (!io.w || e.parent_guid != 0u) io("parent", e.parent_guid); // written only for parented entities
        } else {
            io("parent", e.parent_guid);
        }
        io("collider", e.has_collider); io("complex_col", e.use_complex_collision);
        io("buoyant", e.float_on_water); io("buoy_density", e.buoyancy_density); io("water_buoyancy", e.water_buoyancy_enabled);
        io("body_type", e.phys.body_type); io("shape", e.phys.shape); io("phys_mat", e.phys.material);
        io("mass", e.phys.mass); io("friction", e.phys.friction); io("restitution", e.phys.restitution);
        io("gravity_scale", e.phys.gravity_scale); io("trigger", e.phys.is_trigger); io("ccd", e.phys.ccd);
        io("lock_rot_xz", e.phys.lock_rot_xz); io("start_sleeping", e.phys.start_sleeping);
        io("light_type", e.light->type); io("light_ies", e.light->ies); io("light_color", e.light->color);
        io("light_intensity", e.light->intensity); io("light_range", e.light->range); io("light_radius", e.light->radius);
        io("light_height", e.light->height); io("light_inner", e.light->inner_deg); io("light_outer", e.light->outer_deg);
        io("light_shadows", e.light->shadows);
        io("terrain_size", e.terrain->size); io("terrain_amp", e.terrain->amp); io("terrain_freq", e.terrain->freq);
        io("terrain_seed", e.terrain->seed); io("terrain_alpine", e.terrain->alpine_shader);
        io("terrain_grid", e.terrain->grid); io("terrain_preset", e.terrain->preset); io("terrain_shader", e.terrain->shader_mode);
        io("cam_focal", e.camera->focal_mm); io("cam_aperture", e.camera->aperture); io("cam_focus", e.camera->focus_dist);
        io("cam_dof", e.camera->dof_strength); io("cam_sensor", e.camera->sensor);
        io("pawn_walk", e.pawn->walk_speed); io("pawn_sprint", e.pawn->sprint_speed); io("pawn_eye", e.pawn->eye_height);
        io("pawn_tps", e.pawn->third_person); io("pawn_tps_dist", e.pawn->tps_distance); io("pawn_spawn", e.pawn->active_spawn);
        io("script", e.script_path); io("script_on", e.script_enabled); io("script_ed", e.script_run_in_editor);
        io("cl_saved", e.cloth->saved); io("cl_fab", e.cloth->fabric_type); io("cl_col", e.cloth->color_idx);
        io("cl_grid", e.cloth->grid_res); io("cl_pin", e.cloth->pin_mode); io("cl_horiz", e.cloth->horizontal);
        io("cl_uv", e.cloth->uv_tile); io("cl_mass", e.cloth->mass); io("cl_stiff", e.cloth->stiffness);
        io("cl_bend", e.cloth->bending); io("cl_damp", e.cloth->damping); io("cl_slack", e.cloth->pin_slack);
        io("cl_gy", e.cloth->gravity_y); io("cl_wstr", e.cloth->wind_strength); io("cl_wturb", e.cloth->wind_turbulence);
        io("cl_wyaw", e.cloth->wind_yaw_deg); io("cl_wpitch", e.cloth->wind_pitch_deg); io("cl_wsync", e.cloth->sync_scene_wind);
        io("cl_self", e.cloth->self_collision); io("cl_strain", e.cloth->strain_limiting);
        io("cl_teth", e.cloth->tethers); io("cl_fric", e.cloth->friction);
        // NOVA Grid Material Box parameters
        io("gb_var", e.grid_box_cfg->variant); io("gb_sz", e.grid_box_cfg->size);
        io("gb_dens", e.grid_box_cfg->grid_density); io("gb_dmg", e.grid_box_cfg->damage);
        io("gb_wear", e.grid_box_cfg->wear);
        // NOVA Rigid Body Emitter Pro parameters (Phase 1 + Phase 2!)
        io("em_act", e.emitter->cfg.active); io("em_sh", e.emitter->cfg.shape);
        io("em_ext", e.emitter->cfg.shape_extents); io("em_rate", e.emitter->cfg.rate);
        io("em_bst", e.emitter->cfg.burst_count); io("em_max", e.emitter->cfg.max_active);
        io("em_rec", e.emitter->cfg.recycle_oldest); io("em_life", e.emitter->cfg.lifetime);
        io("em_ky", e.emitter->cfg.kill_y); io("em_spd", e.emitter->cfg.initial_speed);
        io("em_svar", e.emitter->cfg.speed_variation); io("em_sprd", e.emitter->cfg.spread_deg);
        io("em_ang", e.emitter->cfg.angular_speed); io("em_smin", e.emitter->cfg.scale_min);
        io("em_smax", e.emitter->cfg.scale_max); io("em_uscl", e.emitter->cfg.uniform_scale);
        io("em_ovl", e.emitter->cfg.overlap_free_spawn); io("em_seed", e.emitter->cfg.seed);
        io("em_csh", e.emitter->cfg.collider_shape); io("em_bhe", e.emitter->cfg.base_half_extents);
        io("em_pmat", e.emitter->cfg.material); io("em_rest", e.emitter->cfg.restitution);
        io("em_fric", e.emitter->cfg.friction); io("em_gsc", e.emitter->cfg.gravity_scale);
        io("em_ccd", e.emitter->cfg.enable_ccd); io("em_ft", e.emitter->cfg.field_type);
        io("em_fstr", e.emitter->cfg.field_strength); io("em_frad", e.emitter->cfg.field_radius);
        io("em_foff", e.emitter->cfg.field_offset);
        {
            int mp = static_cast<int>(e.emitter->mesh_preset);
            int cp = static_cast<int>(e.emitter->color_palette);
            io("em_mp", mp); io("em_cp", cp);
            if (!io.w) {
                e.emitter->mesh_preset = static_cast<u8>(std::clamp(mp, 0, 6));
                e.emitter->color_palette = static_cast<u8>(std::clamp(cp, 0, 3));
            }
            for (usize wi = 0; wi < 6; ++wi) {
                int wv = static_cast<int>(e.emitter->multi_weights[wi]);
                const char* wkeys[6] = {"em_w0", "em_w1", "em_w2", "em_w3", "em_w4", "em_w5"};
                io(wkeys[wi], wv);
                if (!io.w) e.emitter->multi_weights[wi] = static_cast<u8>(std::clamp(wv, 0, 100));
            }
        }
        io("em_mlbl", e.emitter->source_label); io("em_mpath", e.emitter->emit_material_path);
        io("em_shd", e.emitter->casts_shadow); io("em_multi", e.emitter->multi_mesh_mode);
        io("em_cvar", e.emitter->color_variation); io("em_brad", e.emitter->brush_radius);
        io("em_bdrop", e.emitter->brush_drop_height);
        io("em_stick", e.emitter->cfg.stick_on_impact); io("em_sthr", e.emitter->cfg.stick_impulse_threshold);
        io("em_sparks", e.emitter->cfg.emit_impact_events); io("em_cpath", e.emitter->cache_file_path);
        io("em_fcoh", e.emitter->cfg.flock_cohesion); io("em_fali", e.emitter->cfg.flock_alignment);
        io("em_fsep", e.emitter->cfg.flock_separation); io("em_fsrad", e.emitter->cfg.flock_sep_radius);
        io("em_fnrad", e.emitter->cfg.flock_neighbor_radius); io("em_fspd", e.emitter->cfg.flock_cruise_speed);
        io("em_fwnd", e.emitter->cfg.flock_wander); io("em_fori", e.emitter->cfg.flock_align_orientation);
        io("em_favd", e.emitter->cfg.flock_avoid_obstacles);
        io("em_cgt", e.emitter->cfg.cluster_grow_time); io("em_catt", e.emitter->cfg.cluster_attract);
        io("em_cdmp", e.emitter->cfg.cluster_damping); io("em_cpk", e.emitter->cfg.cluster_packing);
        io("em_cpls", e.emitter->cfg.cluster_pulse); io("em_ccnt", e.emitter->cfg.cluster_count);
        io("em_czg", e.emitter->cfg.cluster_zero_g);
        // Phase 6 Pro: Kinetic Particle Emitter + Rigid Body Forces parameters
        io("em_c4d", e.emitter->pro_studio_mode); io("em_sf", e.emitter->cfg.start_frame);
        io("em_ef", e.emitter->cfg.stop_frame); io("em_vis", e.emitter->cfg.visibility);
        io("em_rspd", e.emitter->cfg.relative_speed); io("em_tang", e.emitter->cfg.tangential);
        io("em_lvar", e.emitter->cfg.lifetime_variation);
        io("em_rvar", e.emitter->cfg.rotation_variation); io("em_escl", e.emitter->cfg.end_scale);
        io("em_esvr", e.emitter->cfg.end_scale_variation); io("em_ah", e.emitter->cfg.angle_horizontal_deg);
        io("em_av", e.emitter->cfg.angle_vertical_deg); io("em_fpos", e.emitter->cfg.follow_position);
        io("em_frot", e.emitter->cfg.follow_rotation); io("em_fdmp", e.emitter->cfg.follow_damping);
        io("em_mscl", e.emitter->cfg.mass_scale); io("em_finc", e.emitter->cfg.force_include_mode);
        io("em_tscl", e.emitter->cfg.time_scale); io("em_sscl", e.emitter->cfg.scene_scale);
        io("em_sbg", e.emitter->cfg.simulate_before_generators);
        io("em_loop", e.emitter->cfg.loop_frame_range); io("em_psf", e.emitter->cfg.project_start_frame);
        io("em_pef", e.emitter->cfg.project_end_frame); io("em_hds", e.emitter->cfg.high_density_solver);
        // NOVA Disintegration FX parameters
        io("dis_txt", e.disintegrator->text); io("dis_lh", e.disintegrator->letter_height);
        io("dis_ld", e.disintegrator->letter_depth); io("dis_shd", e.disintegrator->casts_shadow);
        io("dis_mist", e.disintegrator->emit_mist); io("dis_play", e.disintegrator->cfg.playing);
        io("dis_aswp", e.disintegrator->cfg.auto_sweep); io("dis_lr", e.disintegrator->cfg.sweep_left_to_right);
        io("dis_sspd", e.disintegrator->cfg.sweep_speed); io("dis_ew", e.disintegrator->cfg.effector_width);
        io("dis_en", e.disintegrator->cfg.edge_noise); io("dis_wdir", e.disintegrator->cfg.wind_dir);
        io("dis_wstr", e.disintegrator->cfg.wind_strength); io("dis_cstr", e.disintegrator->cfg.curl_strength);
        io("dis_cfrq", e.disintegrator->cfg.curl_freq); io("dis_gy", e.disintegrator->cfg.gravity_y);
        io("dis_drg", e.disintegrator->cfg.drag); io("dis_spn", e.disintegrator->cfg.spin_speed);
        io("dis_gsz", e.disintegrator->cfg.grain_size); io("dis_fade", e.disintegrator->cfg.fade_time);
        io("dis_cnt", e.disintegrator->cfg.target_grains); io("dis_look", e.disintegrator->cfg.look);
        io("dis_pile", e.disintegrator->cfg.granular_pileup);
        {
            int sax = static_cast<int>(e.disintegrator->cfg.sweep_axis);
            io("dis_ax", sax);
            if (!io.w) e.disintegrator->cfg.sweep_axis = static_cast<u8>(std::clamp(sax, 0, 2));
        }
        io("smart_sspd", e.smart->scan_speed);
        io("smart_pawn", e.smart->ai_pawn_asset);
        // Phase G: guard brain (one text field; only Smart Actors carry it)
        if (io.w) {
            if (e.smart->enabled) {
                std::string aib = nova::gameplay::actor::ai_brain_to_text(e.smart->ai_brain);
                io("smart_aib", aib);
            }
        } else if (io.r) {
            std::string aib;
            if (io.r->get("smart_aib", aib)) nova::gameplay::actor::ai_brain_from_text(aib, e.smart->ai_brain);
        }
        // Prefab instance overrides as a key list. Older scenes lack it and keep overrides_known = false.
        if (io.w) {
            if (e.smart->overrides_known) {
                std::string keys = nova::editor::override_mask_to_keys(smart_override_fields(), e.smart->override_mask);
                io("smart_ovr", keys);
            }
        } else if (io.r) {
            std::string keys;
            if (io.r->get("smart_ovr", keys)) {
                e.smart->override_mask = nova::editor::override_keys_to_mask(smart_override_fields(), keys);
                e.smart->overrides_known = true;
            }
        }
    }
    template <class IO> void kv_settings(IO& io) {
        auto& s = sky;
        io("sun_hour", s.sun_hour); io("sun_azimuth", s.sun_azimuth); io("sun_tilt", s.sun_tilt);
        io("dynamic_sky", s.dynamic_360_sky); io("day_cycle", s.animate_day_cycle); io("day_cycle_speed", s.day_cycle_speed);
        io("sun_intensity", s.sun_intensity); io("sun_color", s.sun_color);
        io("sky_zenith", s.sky_zenith); io("sky_horizon", s.sky_horizon); io("ground_color", s.ground_color);
        io("ambient", s.ambient); io("fog", s.fog_density); io("exposure", s.exposure); io("sky_gain", s.sky_gain);
        io("atmo_air", s.atmo_air); io("atmo_dust", s.atmo_dust); io("atmo_ozone", s.atmo_ozone);
        io("cloud_cov", s.cloud_coverage); io("cloud_size", s.cloud_size); io("cloud_spread", s.cloud_spread);
        io("cloud_alt", s.cloud_altitude); io("cloud_density", s.cloud_density);
        io("bloom", s.bloom); io("saturation", s.saturation); io("preset", s.preset_id);
        io("auto_exposure", s.auto_exposure); io("lumina", s.lumina_living); io("temperature", s.temperature);
        io("tint", s.tint); io("contrast", s.contrast); io("shadow_lift", s.shadow_lift);
        io("sun_softness", s.sun_softness); io("shadow_samples", s.shadow_samples); io("tonemap", s.tonemap_mode);
        io("hdri_intensity", s.hdri_intensity); io("hdri_rotation", s.hdri_rotation_deg);
        io("hdri_blur", s.hdri_backdrop_blur); io("hdri_bg", s.hdri_bg_brightness);
        auto& r = render_controls;
        io("lod_error", r.lod_pixel_error); io("frustum_cull", r.frustum_culling);
        if constexpr (requires { io.w; }) {
            if (!io.w || r.texture_quality != 0u) io("tex_quality", r.texture_quality); // Auto is not written
        } else {
            io("tex_quality", r.texture_quality);
        }
        io("ray_tracing", r.ray_tracing); io("path_tracing", r.path_tracing); io("pt_restore", r.pt_restore);
        io("pt_denoise", r.pt_denoise); io("pt_bounces", r.pt_max_bounces); io("pt_motion_bounces", r.pt_motion_bounces);
        io("pt_firefly", r.pt_firefly_clamp); io("rt_indirect", r.rt_indirect); io("rt_gi_dist", r.rt_gi_distance);
        io("rt_ao_radius", r.rt_ao_radius); io("rt_gi_rays", r.rt_gi_rays); io("rt_reflections", r.rt_reflections);
        io("aa", r.anti_aliasing); io("upscaler", r.upscaler); io("upscale_q", r.upscale_quality);
        io("ng_rr_quality", r.nextgen_rr_quality);
        if constexpr (requires { io.w; }) {
            if (!io.w || !r.texture_streaming) io("tex_stream", r.texture_streaming); // on is not written
            if (!io.w || !r.vsync) io("vsync", r.vsync);
            if (!io.w || r.pure_rt) io("pure_rt", r.pure_rt); // off is not written (older scenes stay byte-identical)
            if (!io.w || !r.mesh_streaming) io("mesh_stream", r.mesh_streaming);
        } else {
            io("tex_stream", r.texture_streaming);
            io("vsync", r.vsync);
            io("pure_rt", r.pure_rt);
            io("mesh_stream", r.mesh_streaming);
        }
        auto& l = camera_rig.lens;
        io("vignette", l.vignette); io("chromatic", l.chromatic_aberration); io("distortion", l.distortion);
        io("grain", l.film_grain); io("dof", l.dof_strength); io("focus_dist", l.focus_distance);
        io("fstop", l.aperture_fstop); io("letterbox", l.letterbox_aspect); io("auto_focus", l.gpu_auto_focus);
        io("focal_mm", camera_rig.focal_length_mm); io("sensor", camera_rig.sensor);
        io("z_near", camera_rig.z_near); io("z_far", camera_rig.z_far); io("custom_clip", camera_rig.custom_clip);
        // AI NavMesh bake settings & linked Player Pawn asset (.nova.pawn.json)
        auto& nm = navmesh_config();
        io("nav_cell_size", nm.cell_size); io("nav_cell_height", nm.cell_height);
        io("nav_agent_radius", nm.agent_radius); io("nav_agent_height", nm.agent_height);
        io("nav_max_climb", nm.max_climb); io("nav_max_slope", nm.max_slope_deg);
        io("pawn_asset", pawn_sys_.asset_path);
        io("play_dbg_keys", play_debug_hotkeys);
        io("world_gravity_on", world_gravity_enabled_);
        io("world_gravity", world_gravity_vec_);
        io("gf_lives", game_flow_.rules.lives); io("gf_respawn", game_flow_.rules.respawn_delay);
        io("gf_keep_vars", game_flow_.rules.keep_vars_between_levels);
        io("gf_autosave", game_flow_.rules.autosave_at_checkpoint);
        io("level_music", level_music_path_); io("level_music_vol", level_music_volume_);
    }
    // Applies the saved ENTX record (if any) to entity `idx`: every field, including physics, lens, pawn...
    void apply_entx_record(int idx, renderer::WorldRenderer& world) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        CraftEntity& e = entities[static_cast<usize>(idx)];
        const auto it = pending_entx_.find(e.guid);
        if (e.guid == 0 || it == pending_entx_.end()) return;
        const std::string prev_mat = e.material_path;
        guerrilla::scnio::KvIO io{nullptr, &it->second};
        kv_entity(io, e);
        pending_entx_.erase(it);
        if (e.kind == EntityKind::Terrain) {
            const auto pt = pending_terrains_.find(e.guid);
            if (pt != pending_terrains_.end()) {
                TerrainRuntime tr{};
                if (tr.hf.deserialize(pt->second)) {
                    terrain_runtimes_[e.guid] = std::move(tr);
                    rebuild_terrain_mesh(world, e, true);
                } else {
                    (void)ensure_terrain_runtime(world, e);
                }
                pending_terrains_.erase(pt);
            } else {
                rebuild_terrain_mesh(world, e, true);
            }
        }
        // Linked instance with a saved mask: the prefab may have changed since the scene was saved.
        if (e.smart->enabled && e.smart->overrides_known && !e.smart->prefab_path.empty()) {
            if (const CraftEntity* ref = prefab_reference_for(e)) {
                (void)nova::editor::merge_from_prefab(smart_override_fields(), e, *ref, e.smart->override_mask);
                e.smart->health = e.smart->max_health;
            }
        }
        if (e.material_path != prev_mat && !e.material_path.empty()) {
            const std::string mp = e.material_path;
            e.material_path = prev_mat;
            ensure_vfs_initialized();
            (void)apply_material_asset_to_entity(asset_vfs_.root() / std::filesystem::path(mp), idx, world, false);
        }
        if (e.kind == EntityKind::Cloth && e.cloth->saved) {
            apply_cloth_props_from_entity(world, e);
        }
        if (e.kind == EntityKind::RigidEmitter) {
            (void)resolve_emitter_mesh(e, world);
            sync_emitter_variant_specs(e);
            if (e.emitter->color_variation) ensure_rigid_emitter_palettes(world);
            if (!e.emitter->emit_material_path.empty()) {
                ensure_vfs_initialized();
                (void)apply_material_asset_to_entity(asset_vfs_.root() / std::filesystem::path(e.emitter->emit_material_path),
                                                     idx, world, false);
            }
            if (!e.emitter->cache_file_path.empty()) {
                std::error_code cec;
                const std::filesystem::path cp(reinterpret_cast<const char8_t*>(e.emitter->cache_file_path.c_str()));
                if (std::filesystem::exists(cp, cec)) {
                    auto& em = get_or_create_rigid_emitter(e);
                    (void)em.load_cache_file(cp);
                }
            }
        }
        if (e.kind == EntityKind::Disintegrator) {
            rebuild_disintegrator_text(idx, world);
        }
        physics_world_dirty_ = true;
    }
    void adopt_saved_guid(CraftEntity& e, u64 g) {
        if (g == 0) return;
        e.guid = g;
        next_entity_guid_ = std::max(next_entity_guid_, g + 1);
    }

    // Rotating autosave (3 slots in Scenes/Autosave): never overwrites the user's own scene file.
    void autosave_rotating() {
        std::filesystem::path dir;
        if (project_active && !current_project_root.empty()) {
            dir = current_project_root / "Scenes" / "Autosave";
        } else {
            ensure_vfs_initialized();
            dir = asset_vfs_.root() / "Scenes" / "Autosave";
        }
        autosave_slot_ = (autosave_slot_ % 3) + 1;
        if (save_scene_json(dir / std::format("autosave_{}.nscene", autosave_slot_), true)) {
            autosave_timer_ = 0.0f;
        }
    }
    // GPU lost (Vulkan device lost): writes the scene being edited to Scenes/Autosave/recovery_<UTC time>.nscene.
    // CPU only, never touches the device. During Play / Simulate it saves the edit from before Play started,
    // not the game state. Returns the file written, or an empty path (exported game, or the save failed).
    std::filesystem::path save_recovery_after_gpu_loss() {
        if (standalone_game_mode) return {};
        std::filesystem::path dir;
        if (project_active && !current_project_root.empty()) {
            dir = current_project_root / "Scenes" / "Autosave";
        } else {
            ensure_vfs_initialized();
            dir = asset_vfs_.root() / "Scenes" / "Autosave";
        }
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        const std::filesystem::path path = dir / std::format("recovery_{:%Y%m%d_%H%M%S}.nscene", now);

        std::vector<CraftEntity>* edited = nullptr;
        bool swap_sky = false;
        if (!editor_mode && !play_snapshot_.empty()) {
            edited = &play_snapshot_;
            swap_sky = true;
        } else if (physics_sim_in_editor_ && !editor_sim_snapshot_.empty()) {
            edited = &editor_sim_snapshot_;
        }
        if (edited) std::swap(entities, *edited);
        if (swap_sky) std::swap(sky, play_sky_snapshot_);
        const bool ok = save_scene_json(path, /*autosave=*/true);
        if (swap_sky) std::swap(sky, play_sky_snapshot_);
        if (edited) std::swap(entities, *edited);
        return ok ? path : std::filesystem::path{};
    }
    void tick_autosave(f32 dt) {
        if (!editor_mode || !scene_dirty || import_job_ || !import_queue_.empty()) { autosave_timer_ = 0.0f; return; }
        autosave_timer_ += dt;
        if (autosave_timer_ >= 180.0f) autosave_rotating(); // every 3 minutes of unsaved work
    }

    bool save_active_scene() {
        if (import_job_ || !import_queue_.empty()) {
            toast("Wait for model imports to finish before saving");
            return false;
        }
        std::filesystem::path path = current_scene_path;
        if (path.empty()) {
            path = save_scene_file_dialog();
            on_os_dialog_closed();
        }
        if (path.empty()) return false;
        return save_scene_json(path);
    }

    // ---- Standalone Game Exporter (zero-editor packaged build!) ----
    void mount_standalone_assets(const std::filesystem::path& assets_dir) {
        std::error_code ec;
        if (!assets_dir.empty() && std::filesystem::exists(assets_dir, ec)) {
            asset_vfs_.set_root(assets_dir, "Assets", /*scaffold=*/false, /*enable_watcher=*/false);
            vfs_initialized_ = true;
        }
    }

    static std::filesystem::path current_executable_path() {
#ifdef _WIN32
        wchar_t buf[4096]{};
        const DWORD n = GetModuleFileNameW(nullptr, buf, 4096);
        if (n > 0 && n < 4096) return std::filesystem::path(buf);
#endif
        return {};
    }

    void open_export_game_window() {
        if (!export_ui_.initialized) {
            export_ui_.initialized = true;
            export_ui_.cfg.title = (project_active && !current_project_name.empty())
                                       ? current_project_name : std::string("My NOVA Game");
            export_ui_.cfg.exe_name = guerrilla::sanitize_game_filename(export_ui_.cfg.title) + ".exe";
            if (!current_scene_path.empty()) {
                export_ui_.cfg.start_scene = "Scenes/" + current_scene_path.filename().string();
            } else {
                export_ui_.cfg.start_scene = "Scenes/MainLevel.nscene";
            }
            const std::filesystem::path exe_p = current_executable_path();
            if (project_active && !current_project_root.empty()) {
                export_ui_.output_parent_dir = (current_project_root / "Builds").string();
            } else if (!exe_p.empty()) {
                export_ui_.output_parent_dir = (exe_p.parent_path() / "ExportedGames").string();
            } else {
                export_ui_.output_parent_dir = "ExportedGames";
            }
        }
        win_export_game_.open = true;
        win_export_game_.minimized = false;
        win_export_game_.z_order = ++floating_z_counter_;
    }

    guerrilla::GameExportResult export_standalone_game(const guerrilla::GameExportConfig& cfg,
                                                       const std::filesystem::path& out_parent) {
        if (import_job_ || !import_queue_.empty()) {
            guerrilla::GameExportResult r{};
            r.error = "Wait for active model imports to finish before exporting.";
            toast(r.error);
            return r;
        }
        ensure_vfs_initialized();
        const std::filesystem::path exe_p = current_executable_path();
        std::filesystem::path engine_assets = exe_p.parent_path() / "assets";
        std::error_code ec;
        if (!std::filesystem::exists(engine_assets, ec)) {
            engine_assets = std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR);
        }
        std::filesystem::path proj_assets = asset_vfs_.root();
        // Collect all scene-referenced external assets (models, HDRI, pawn, scripts, prefabs, materials)
        std::vector<std::filesystem::path> refs;
        auto push_ref = [&](const std::string& s) {
            if (!s.empty()) refs.emplace_back(s);
        };
        push_ref(sky.hdri_path);
        push_ref("viewmodels/fps_ak74m.glb"); // loaded at boot by the runtime (procedural rifle if absent)
        push_ref(pawn_sys_.asset_path);
        push_ref(pawn_sys_.animator.character_path());
        push_ref(pawn_sys_.weapon_model_path);
        push_ref(game_ui_studio_.dynamic_icon_path);
        for (const auto& [dk, dp] : game_ui_studio_.dynamic_images) {
            (void)dk;
            push_ref(dp);
        }
        guerrilla::GameExportConfig eff_cfg = cfg;
        if (!game_ui_studio_.active_hud_manifest.empty()) {
            eff_cfg.hud_ui = "ui/" + std::filesystem::path(game_ui_studio_.active_hud_manifest).filename().string();
        }
        if (!game_ui_studio_.active_menu_manifest.empty()) {
            eff_cfg.menu_ui = "ui/" + std::filesystem::path(game_ui_studio_.active_menu_manifest).filename().string();
        }
        for (const auto& e : entities) {
            push_ref(e.source_path);
            push_ref(e.material_path);
            push_ref(e.script_path);
            push_ref(e.smart->prefab_path);
            push_ref(e.smart->ai_pawn_asset);
        }
        // Automatically bundle custom Particle FX, Cutscenes, and Localization tables into exported games (Phase J)
        for (const char* sub : {"fx", "cutscenes", "localization"}) {
            const auto dir = proj_assets / sub;
            if (std::filesystem::exists(dir, ec)) {
                for (const auto& de : std::filesystem::recursive_directory_iterator(dir, ec)) {
                    if (!de.is_regular_file()) continue;
                    const auto rel = std::filesystem::relative(de.path(), proj_assets, ec);
                    if (!ec && !rel.empty()) refs.push_back(rel);
                }
            }
        }
        auto save_fn = [this](const std::filesystem::path& dst_scene) -> bool {
            return save_scene_json(dst_scene, /*autosave=*/true);
        };
        bool runtime_is_editor = true;
        const std::filesystem::path runtime_exe = guerrilla::find_shipping_runtime(exe_p, runtime_is_editor);
        export_ui_.last_result = guerrilla::package_standalone_game(
            eff_cfg, out_parent, runtime_exe, engine_assets, proj_assets, save_fn, refs);
        export_ui_.last_result.runtime_is_editor_binary = runtime_is_editor;
        if (export_ui_.last_result.ok) {
            const f64 mb = static_cast<f64>(export_ui_.last_result.total_bytes) / (1024.0 * 1024.0);
            if (runtime_is_editor) {
                // Still a working game, but the copied exe is the full Studio (reachable with --editor).
                NOVA_WARN("ExportGame", "nova_game.exe not found beside {}; shipped the Studio exe instead",
                          exe_p.string());
                toast(std::format("Exported {} ({:.1f} MB) - WARNING: nova_game.exe missing, Studio exe was shipped",
                                  export_ui_.last_result.output_dir.filename().string(), mb));
            } else {
                toast(std::format("Exported Game -> {} ({} files, {:.1f} MB)",
                                  export_ui_.last_result.output_dir.filename().string(),
                                  export_ui_.last_result.files_copied, mb));
            }
        } else {
            toast("Export failed: " + export_ui_.last_result.error);
        }
        return export_ui_.last_result;
    }

    // Texture quality -> largest texture side uploaded (0 = full). Auto: full resolution with >= 10 GB of VRAM,
    // 2048 px with >= 6 GB, 1024 px below (render item 4.B).
    [[nodiscard]] u32 texture_cap_for(u64 vram_total_bytes) const noexcept {
        static constexpr u32 kCaps[] = {0u, 0u, 2048u, 1024u, 512u};
        const u32 tq = std::min<u32>(render_controls.texture_quality, 4u);
        if (tq != 0u) return kCaps[tq];
        if (texture_streaming_on()) return 0u; // the streamer fits textures into VRAM by itself
        if (vram_total_bytes == 0u || vram_total_bytes >= (10ull << 30)) return 0u;
        return vram_total_bytes >= (6ull << 30) ? 2048u : 1024u;
    }

    // Texture mip streaming (render item 4.B): on unless the Render panel or NOVA_NO_TEX_STREAMING=1 turns it off.
    [[nodiscard]] bool texture_streaming_on() const noexcept {
        static const bool env_off = std::getenv("NOVA_NO_TEX_STREAMING") != nullptr;
        return render_controls.texture_streaming && !env_off;
    }
    // Where VRAM goes, by kind (mesh streaming, render item 6). Multi-line, MB.
    [[nodiscard]] static std::string vram_breakdown_text(const renderer::WorldRenderer& world, const rhi::Device& dev) {
        const auto mb = [](u64 b) { return static_cast<f64>(b) / (1024.0 * 1024.0); };
        const rhi::Device::VramStats v = dev.vram_stats();
        const rhi::Device::TextureMemoryStats t = dev.texture_memory_stats();
        const rhi::Device::GeometryMemoryStats g = dev.geometry_memory_stats();
        const renderer::WorldRenderer::GeometryReport r = world.geometry_report();
        const u64 geo_buffers = g.vertex_bytes + g.index_bytes + g.storage_bytes + g.uniform_bytes + g.indirect_bytes;
        return std::format(
            "VRAM used {:.0f} / budget {:.0f} MB\n"
            "  textures   {:.0f} MB (assets {:.0f}, render targets {:.0f}; streamed {:.0f} of {:.0f} full)\n"
            "  buffers    {:.0f} MB (vertex {:.0f} | index {:.0f} | storage {:.0f} | other {:.0f})\n"
            "  BLAS       {:.0f} MB in {} (+ scratch {:.0f}) | TLAS {:.0f} MB\n"
            "  meshes     {} : buffers {:.0f} MB, BLAS {:.0f} MB\n"
            "  VGEO       {} : mega VB/IB {:.0f} MB | compact {:.0f} MB | RT indices {:.0f} MB | BLAS {:.0f} MB "
            "| {} clusters, {}k leaf tris\n"
            "  mesh streaming {}: {} streamable, {} full / {} proxy / {} released ({} loading, {} draws waiting) | "
            "full {:.0f} MB, proxies {:.0f} MB, saved {:.0f} MB, pool {:.0f} MB | in {} out {} released {} restored {} | "
            "cache {} written, {} failed, {:.0f} MB read",
            mb(v.used_bytes), mb(v.budget_bytes), mb(t.total_bytes), mb(t.asset_bytes), mb(t.total_bytes - t.asset_bytes),
            mb(t.streamable_resident_bytes), mb(t.streamable_full_bytes), mb(geo_buffers), mb(g.vertex_bytes),
            mb(g.index_bytes), mb(g.storage_bytes), mb(g.uniform_bytes + g.indirect_bytes), mb(g.blas_bytes),
            g.blas_count, mb(g.blas_scratch_bytes), mb(g.tlas_bytes), r.meshes, mb(r.mesh_buffers), mb(r.mesh_blas),
            r.vgeos, mb(r.vgeo_mega), mb(r.vgeo_compact), mb(r.vgeo_rt_indices), mb(r.vgeo_blas), r.vgeo_clusters,
            r.vgeo_leaf_tris / 1000u, world.mesh_streaming_stats().enabled ? "on" : "off",
            world.mesh_streaming_stats().streamable, world.mesh_streaming_stats().full,
            world.mesh_streaming_stats().proxy, world.mesh_streaming_stats().released,
            world.mesh_streaming_stats().loading, world.mesh_streaming_stats().dropped_draws,
            mb(world.mesh_streaming_stats().full_bytes), mb(world.mesh_streaming_stats().proxy_bytes),
            mb(world.mesh_streaming_stats().saved_bytes), mb(world.mesh_streaming_stats().pool_bytes),
            world.mesh_streaming_stats().promoted_total, world.mesh_streaming_stats().demoted_total,
            world.mesh_streaming_stats().released_total, world.mesh_streaming_stats().restored_total,
            world.mesh_streaming_stats().cache_writes, world.mesh_streaming_stats().cache_failures,
            mb(world.mesh_streaming_stats().disk_bytes_read));
    }

    void sync_texture_streaming(renderer::WorldRenderer& world) const {
        const bool on = texture_streaming_on();
        if (world.texture_streaming().enabled != on) {
            renderer::WorldRenderer::TextureStreamingSettings s = world.texture_streaming();
            s.enabled = on;
            world.set_texture_streaming(s);
        }
        // Mesh streaming (render item 6): on unless the Render panel or NOVA_NO_MESH_STREAMING=1 turns it off.
        static const bool mesh_env_off = std::getenv("NOVA_NO_MESH_STREAMING") != nullptr;
        const bool mesh_on = render_controls.mesh_streaming && !mesh_env_off;
        if (world.mesh_streaming().enabled != mesh_on) {
            renderer::WorldRenderer::MeshStreamingSettings ms = world.mesh_streaming();
            ms.enabled = mesh_on;
            world.set_mesh_streaming(ms);
        }
    }

    // Scene regression check (CLI: --headless --scene-check <in> <out>). Loads a scene the way the editor does,
    // finishes every async model import (entities of imported models are created there), then saves it. Two engine
    // builds that load and save a scene identically produce identical files; tools/scene_check.py compares them.
    bool run_scene_check(const std::filesystem::path& in, const std::filesystem::path& out,
                         renderer::WorldRenderer& world) {
        if (!load_scene_json(in, world)) return false;
        const auto t0 = std::chrono::steady_clock::now();
        while (import_job_ || !import_queue_.empty()) {
            tick_async_import(world);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if (std::chrono::steady_clock::now() - t0 > std::chrono::minutes(10)) return false;
        }
        std::error_code ec;
        if (out.has_parent_path()) std::filesystem::create_directories(out.parent_path(), ec);
        return save_scene_json(out, /*autosave=*/true);
    }

    bool save_scene_as() {
        if (import_job_ || !import_queue_.empty()) {
            toast("Wait for model imports to finish before saving");
            return false;
        }
        const auto chosen = save_scene_file_dialog();
        on_os_dialog_closed();
        if (chosen.empty()) return false;
        const auto path = nscene_path_for(chosen);
        std::string new_startup;
        if (project_active) {
            std::error_code ec;
            const auto abs_path = std::filesystem::absolute(path, ec).lexically_normal();
            if (ec) { toast("Save As path is not available"); return false; }
            const auto abs_root = std::filesystem::absolute(current_project_root, ec).lexically_normal();
            if (ec) { toast("Project folder is not available"); return false; }
            const auto rel = abs_path.lexically_relative(abs_root);
            if (rel.empty() || *rel.begin() == ".." || rel.is_absolute()) {
                toast("Save As must stay inside the project folder");
                return false;
            }
            new_startup = path_generic_utf8(rel);
        }
        if (project_active) {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec) { toast("Save As folder could not be created"); return false; }
        }
        if (!save_scene_json(path)) return false;
        if (project_active) {
            const std::string previous = project_startup_scene_;
            project_startup_scene_ = new_startup;
            if (!write_project_manifest()) {
                project_startup_scene_ = previous;
                toast("Scene saved, but project startup path could not be updated");
                return false;
            }
        }
        return true;
    }

    WindowAction perform_project_action(ProjectAction action, renderer::WorldRenderer& world) {
        pending_project_action_ = ProjectAction::None;
        if (action != ProjectAction::OpenRoseDeMaiShowcase && action != ProjectAction::None &&
            action != ProjectAction::ExitApp && action != ProjectAction::Home) {
            if (rose_active_) {
                world.clear_hdri_environment();
                rose_hdri_uploaded_mode_ = -1;
            }
            rose_active_ = false;
            rose_prop_live_ = false;
            rose_mist_.drops.clear();
            viewport_maximized = false;
        }
        switch (action) {
        case ProjectAction::ExitApp:
            show_exit_dialog_ = false;
            return WindowAction::Close;
        case ProjectAction::Home:
            show_exit_dialog_ = false;
            project_hub = true;
            return WindowAction::None;
        case ProjectAction::OpenProject: {
            const auto path = open_project_file_dialog();
            on_os_dialog_closed();
            if (!path.empty()) (void)open_project(path, world);
            break;
        }
        case ProjectAction::OpenRecent:
            if (!pending_project_path_.empty()) (void)open_project(pending_project_path_, world);
            pending_project_path_.clear();
            break;
        case ProjectAction::NewEmpty:
        case ProjectAction::NewVillage: {
            const auto path = save_project_file_dialog();
            on_os_dialog_closed();
            if (!path.empty()) (void)create_project(path, action == ProjectAction::NewVillage, world);
            break;
        }
        case ProjectAction::OpenClayGi:
            project_hub = false;
            editor_mode = true;
            load_clay_gi_scene(world);
            break;
        case ProjectAction::OpenEmptyLevel:
            project_hub = false;
            editor_mode = true;
            load_empty_level(world);
            break;
        case ProjectAction::OpenPitchBlackEmptyLevel:
            project_hub = false;
            editor_mode = true;
            load_pitch_black_empty_level(world);
            break;
        case ProjectAction::OpenLimestoneFloor:
            project_hub = false;
            editor_mode = true;
            rose_active_ = false;
            load_limestone_floor_scene(world, 2048u);
            break;
        case ProjectAction::OpenRoseDeMaiShowcase:
            project_hub = false;
            editor_mode = true;
            load_rose_de_mai_showcase(world);
            break;
        case ProjectAction::OpenShaderBenchmark:
            project_hub = false;
            editor_mode = true;
            load_shader_benchmark_scene(world);
            break;
        case ProjectAction::OpenFractureArena:
            project_hub = false;
            editor_mode = true;
            load_fracture_arena_level(world);
            break;
        case ProjectAction::OpenTechShowcaseDemo:
            project_hub = false;
            editor_mode = true;
            load_tech_showcase_demo(world);
            break;
        case ProjectAction::ImportLegacy: {
            const auto scene = open_scene_file_dialog();
            if (scene.empty()) break;
            const auto path = save_project_file_dialog();
            if (!path.empty()) (void)import_legacy_scene(scene, path, world);
            break;
        }
        case ProjectAction::None: break;
        }
        return WindowAction::None;
    }

    WindowAction request_project_action(ProjectAction action, renderer::WorldRenderer& world) {
        if (has_unsaved_changes()) {
            pending_project_action_ = action;
            show_exit_dialog_ = true;
            return WindowAction::None;
        }
        return perform_project_action(action, world);
    }

    WindowAction resolve_exit_dialog(bool save, bool discard, renderer::WorldRenderer& world) {
        if (save) {
            if (import_job_ || !import_queue_.empty()) {
                toast("Wait for model imports to finish before saving");
                return WindowAction::None;
            }
            if (!save_active_scene()) return WindowAction::None;
            scene_dirty = false;
        } else if (discard) {
            const ProjectAction pending = pending_project_action_;
            if (import_job_ || !import_queue_.empty()) cancel_async_import();
            if (conversion_pending_save_) {
                std::error_code ec;
                std::filesystem::remove_all(current_project_root, ec);
                conversion_pending_save_ = false;
                loading_scene_ = false;
                project_active = false;
                current_project_manifest.clear();
                current_project_root.clear();
                current_project_name.clear();
                current_scene_path.clear();
                project_hub = true;
            } else if (pending == ProjectAction::Home) {
                if (!current_scene_path.empty()) (void)load_scene_json(current_scene_path, world);
                else create_new_scene(world, false);
            }
            scene_dirty = false;
        } else {
            show_exit_dialog_ = false;
            pending_project_action_ = ProjectAction::None;
            pending_project_path_.clear();
            return WindowAction::None;
        }
        const ProjectAction action = pending_project_action_;
        show_exit_dialog_ = false;
        return perform_project_action(action, world);
    }

    // Export current scene entities + visibility + locks + VGEO slice masks + source paths + sky as .nova.json
    // Saves the scene as a .nscene container: SCNT (scene graph + settings), PMSH (editable meshes), INFO.
    // `autosave` = silent background copy: does not change the current scene path / dirty flag.
    bool save_scene_json(const std::filesystem::path& req_path, bool autosave = false) {
        const std::filesystem::path path = nscene_path_for(req_path);
        for (auto& ge : entities) (void)ensure_entity_guid(ge); // stable identity across save / load
        std::ostringstream f;
        auto esc = [](std::string_view s) {
            std::string out;
            out.reserve(s.size() + 8);
            for (char c : s) {
                if (c == '\\') out += "\\\\";
                else if (c == '"') out += "\\\"";
                else if (c != '\r' && c != '\n') out += c;
            }
            return out;
        };
        f << "{\n"
          << "  \"engine\": \"NOVA PRISM\",\n"
          << "  \"version\": 3,\n"
          << "  \"blank_scene\": " << (blank_scene ? "true" : "false") << ",\n"
          << "  \"clay_scene\": " << (clay_scene ? "true" : "false") << ",\n"
          << "  \"benchmark_scene\": " << (bm_scene_active_ ? "true" : "false") << ",\n"
          << "  \"sun_hour\": " << std::format("{:.3f}", sky.sun_hour) << ",\n"
          << "  \"sky_preset\": " << sky.preset_id << ",\n"
          << std::format("  \"sun_intensity\": {:.4f},\n", sky.sun_intensity)
          << std::format("  \"sun_color\":[{:.4f},{:.4f},{:.4f}],\n", sky.sun_color.x, sky.sun_color.y, sky.sun_color.z)
          << std::format("  \"sky_zenith\":[{:.4f},{:.4f},{:.4f}],\n", sky.sky_zenith.x, sky.sky_zenith.y, sky.sky_zenith.z)
          << std::format("  \"sky_horizon\":[{:.4f},{:.4f},{:.4f}],\n", sky.sky_horizon.x, sky.sky_horizon.y, sky.sky_horizon.z)
          << std::format("  \"ground_color\":[{:.4f},{:.4f},{:.4f}],\n", sky.ground_color.x, sky.ground_color.y, sky.ground_color.z)
          << std::format("  \"ambient\": {:.4f}, \"fog_density\": {:.7f}, \"exposure\": {:.4f},\n", sky.ambient, sky.fog_density, sky.exposure)
          << std::format("  \"bloom\": {:.4f}, \"saturation\": {:.4f}, \"sky_gain\": {:.4f},\n",
                         sky.bloom, sky.saturation, sky.sky_gain)
          << std::format("  \"hdri_path\":\"{}\", \"hdri_intensity\": {:.4f}, \"hdri_rotation\": {:.2f}, \"hdri_blur\": {:.3f}, \"hdri_bg\": {:.4f},\n",
                         esc(sky.hdri_path), sky.hdri_intensity, sky.hdri_rotation_deg, sky.hdri_backdrop_blur, sky.hdri_bg_brightness)
          << "  \"entities\": [\n";
        auto safe_f = [](f32 v, f32 fallback = 0.0f) noexcept -> f32 {
            return std::isfinite(v) ? v : fallback;
        };
        for (usize i = 0; i < entities.size(); ++i) {
            const auto& e = entities[i];
            f << std::format(
                "    {{\"name\":\"{}\",\"kind\":{},\"visible\":{},\"locked\":{},\"slice_mask\":{},\"source\":\"{}\","
                "\"pos\":[{:.3f},{:.3f},{:.3f}],\"rot\":[{:.2f},{:.2f},{:.2f}],\"scale\":[{:.4f},{:.4f},{:.4f}],"
                "\"uv_tile\":[{:.3f},{:.3f}],\"uv_offset\":[{:.3f},{:.3f}],\"uv_rot\":{:.2f},\"pom\":{:.4f},"
                "\"world_lock\":{},\"native_inv\":{:.5f},\"two_sided\":{},\"casts_shadow\":{},\"collider\":{},\"light_type\":{},\"light_ies\":{},\"light_color\":[{:.3f},{:.3f},{:.3f}],\"light_intensity\":{:.3f},\"light_range\":{:.3f},\"light_radius\":{:.3f},\"light_height\":{:.3f},\"light_inner\":{:.2f},\"light_outer\":{:.2f},\"light_shadows\":{},"
                "\"terrain_size\":{:.3f},\"terrain_amp\":{:.3f},\"terrain_freq\":{:.5f},\"terrain_seed\":{:.2f},\"terrain_alpine\":{},"
                "\"mat_asset\":\"{}\",\"group_id\":{},\"script\":\"{}\",\"script_on\":{},\"script_ed\":{},\"guid\":{},"
                "\"smart_on\":{},\"smart_role\":{},\"smart_prefab\":\"{}\",\"smart_mtag\":\"{}\","
                "\"smart_hp\":{:.2f},\"smart_destr\":{},\"smart_expl\":{},\"smart_br\":{:.2f},\"smart_tnt\":{:.2f},"
                "\"smart_inter\":{},\"smart_prompt\":\"{}\",\"smart_tr\":{:.2f},\"smart_auto\":{},\"smart_lock\":{},\"smart_slide\":{},\"smart_open\":{:.2f},\"smart_spd\":{:.2f},"
                "\"smart_cov\":{},\"smart_vlt\":{},\"smart_arc\":{:.2f},\"smart_rng\":{:.2f},\"smart_lguid\":{},\"smart_lguid2\":{},\"smart_lact\":{},\"smart_dly\":{:.2f},\"smart_once\":{}}}{}\n",
                esc(e.name), static_cast<int>(e.kind), e.visible ? "true" : "false", e.locked ? "true" : "false",
                e.vgeo_slice_mask, esc(project_source_reference(e.source_path)),
                safe_f(e.position.x), safe_f(e.position.y), safe_f(e.position.z),
                safe_f(e.rotation_deg.x), safe_f(e.rotation_deg.y), safe_f(e.rotation_deg.z),
                safe_f(e.scale.x, 1.0f), safe_f(e.scale.y, 1.0f), safe_f(e.scale.z, 1.0f),
                safe_f(e.uv_tile.x, 1.0f), safe_f(e.uv_tile.y, 1.0f), safe_f(e.uv_offset.x), safe_f(e.uv_offset.y),
                safe_f(e.uv_rotation_deg), safe_f(e.pom_depth), e.world_lock_uv ? "true" : "false", safe_f(e.native_scale_inv, 1.0f),
                e.two_sided ? "true" : "false", e.casts_shadow ? "true" : "false", e.has_collider ? "true" : "false",
                static_cast<int>(e.light->type), static_cast<int>(e.light->ies), safe_f(e.light->color.x, 1.0f), safe_f(e.light->color.y, 1.0f), safe_f(e.light->color.z, 1.0f),
                safe_f(e.light->intensity), safe_f(e.light->range, 16.0f), safe_f(e.light->radius, 0.16f), safe_f(e.light->height, 0.6f), safe_f(e.light->inner_deg, 22.0f), safe_f(e.light->outer_deg, 44.0f),
                e.light->shadows ? "true" : "false", safe_f(e.terrain->size, 110.0f), safe_f(e.terrain->amp, 16.0f), safe_f(e.terrain->freq, 0.032f), safe_f(e.terrain->seed, 42.0f),
                e.terrain->alpine_shader ? "true" : "false",
                esc(e.material_path), e.group_id,
                esc(e.script_path), e.script_enabled ? "true" : "false", e.script_run_in_editor ? "true" : "false",
                e.guid,
                e.smart->enabled ? "true" : "false", static_cast<int>(e.smart->role), esc(e.smart->prefab_path),
                esc(e.smart->enabled ? infer_mesh_tag(e) : std::string{}),
                safe_f(e.smart->max_health, 100.0f), e.smart->destructible ? "true" : "false", e.smart->explosive ? "true" : "false",
                safe_f(e.smart->blast_radius, 8.0f), safe_f(e.smart->blast_tnt_kg, 5.0f),
                e.smart->interactable ? "true" : "false", esc(e.smart->interact_prompt),
                safe_f(e.smart->trigger_radius, 2.8f), e.smart->auto_trigger ? "true" : "false", e.smart->locked_actor ? "true" : "false",
                e.smart->door_sliding ? "true" : "false", safe_f(e.smart->open_amount, 95.0f), safe_f(e.smart->open_speed, 3.4f),
                e.smart->ai_cover_slot ? "true" : "false", e.smart->vaultable ? "true" : "false",
                safe_f(e.smart->scan_arc_deg, 60.0f), safe_f(e.smart->scan_range, 15.0f), e.smart->link_target_guid, e.smart->link_target_guid_2,
                static_cast<int>(e.smart->link_action), safe_f(e.smart->signal_delay_sec), e.smart->trigger_one_shot ? "true" : "false",
                (i + 1 < entities.size()) ? "," : "");
        }
        f << "  ],\n"
          << "  \"sgb_buildings\": [\n";
        {
            std::vector<const renderer::BuildingBlueprint*> all_bps;
            for (const auto& bp : sgb_finalized_bps_) {
                if (!bp.nodes.empty()) all_bps.push_back(&bp);
            }
            if (!sgb_bp_.nodes.empty()) all_bps.push_back(&sgb_bp_);
            for (usize bi = 0; bi < all_bps.size(); ++bi) {
                const auto& bp = *all_bps[bi];
                f << std::format(
                    "    {{\"sgb_building\":1,\"base_y\":{:.4f},\"closed\":{},\"wh\":{:.3f},\"wt\":{:.3f},"
                    "\"fh\":{:.3f},\"fo\":{:.3f},\"rt\":{:.3f},\"ro\":{:.3f},\"style\":{},"
                    "\"sf\":{},\"sw\":{},\"so\":{},\"sr\":{},\"sp\":{},\"fl\":{},\"rk\":{},\"rp\":{:.2f},\"nodes\":[",
                    bp.base_y, bp.closed ? "true" : "false",
                    bp.cfg.wall_height, bp.cfg.wall_thickness,
                    bp.cfg.foundation_height, bp.cfg.foundation_outset,
                    bp.cfg.roof_thickness, bp.cfg.roof_overhang,
                    static_cast<int>(bp.cfg.style),
                    bp.cfg.show_foundations ? "true" : "false",
                    bp.cfg.show_walls ? "true" : "false",
                    bp.cfg.show_openings ? "true" : "false",
                    bp.cfg.show_roof ? "true" : "false",
                    bp.cfg.show_props ? "true" : "false",
                    bp.cfg.floors, static_cast<int>(bp.cfg.roof_kind), bp.cfg.roof_pitch_deg);
                for (usize ni = 0; ni < bp.nodes.size(); ++ni) {
                    f << std::format("[{:.4f},{:.4f}]{}", bp.nodes[ni].x, bp.nodes[ni].y,
                                     (ni + 1 < bp.nodes.size()) ? "," : "");
                }
                f << "],\"openings\":[";
                for (usize oi = 0; oi < bp.openings.size(); ++oi) {
                    const auto& op = bp.openings[oi];
                    f << std::format("[{},{},{:.4f},{:.4f},{:.4f},{:.4f},{}]{}",
                                     op.wall_index, static_cast<int>(op.kind),
                                     op.u_center, op.v_bottom, op.width, op.height, op.floor,
                                     (oi + 1 < bp.openings.size()) ? "," : "");
                }
                f << "],\"props\":[";
                for (usize pi = 0; pi < bp.props.size(); ++pi) {
                    const auto& pr = bp.props[pi];
                    f << std::format("[{},{},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f},{:.4f}]{}",
                                     pr.wall_index, static_cast<int>(pr.kind),
                                     pr.u_center, pr.v_height,
                                     pr.world_pos.x, pr.world_pos.y, pr.world_pos.z,
                                     pr.normal.x, pr.normal.y, pr.normal.z, pr.length,
                                     (pi + 1 < bp.props.size()) ? "," : "");
                }
                f << "]}" << ((bi + 1 < all_bps.size()) ? "," : "") << "\n";
            }
        }
        {
            const std::string anim_json = anim_save_block();
            if (anim_json.empty()) f << "  ]\n}\n";
            else f << "  ],\n  \"animation\": " << anim_json << "\n}\n";
        }
        std::vector<guerrilla::scnio::Chunk> chunks;
        {
            guerrilla::scnio::Chunk c;
            c.tag = guerrilla::scnio::kTagSceneGraph;
            const std::string s = f.str();
            c.data.assign(s.begin(), s.end());
            chunks.push_back(std::move(c));
        }
        usize n_meshes = 0;
        {
            // Editable meshes (modelled, retopologised, converted, floors) in binary: they used to be lost on reload.
            guerrilla::scnio::Writer w;
            std::vector<const CraftEntity*> list;
            for (const auto& e : entities) {
                if (e.poly_mesh.has_value() && !e.poly_mesh->empty() && e.name.rfind("SGB_", 0) != 0) list.push_back(&e);
            }
            w.u32v(static_cast<u32>(list.size()));
            for (const CraftEntity* e : list) {
                w.str(e->name);
                w.u32v(static_cast<u32>(e->poly_slot_colors.size()));
                for (const auto& c : e->poly_slot_colors) w.vec4(c);
                guerrilla::scnio::write_poly_mesh(w, *e->poly_mesh);
            }
            n_meshes = list.size();
            guerrilla::scnio::Chunk c;
            c.tag = guerrilla::scnio::kTagPolyMeshes;
            c.data = std::move(w.buf);
            chunks.push_back(std::move(c));
            if (!list.empty()) {
                // PMGD: the owner GUID of each PMSH record, so loading restores an edited mesh onto its own entity
                // even when two entities share a name or one was renamed. Older engines skip the unknown chunk.
                guerrilla::scnio::Writer gw;
                gw.u32v(static_cast<u32>(list.size()));
                for (const CraftEntity* e : list) gw.u64v(e->guid);
                guerrilla::scnio::Chunk gc;
                gc.tag = guerrilla::scnio::kTagPolyGuids;
                gc.data = std::move(gw.buf);
                chunks.push_back(std::move(gc));
            }
        }
        {
            // TERR: lossless binary heightfield + 4-layer biome splatmap for every sculpted Terrain entity.
            std::vector<std::pair<u64, const world::TerrainHeightfield*>> terrains;
            for (auto& e : entities) {
                if (e.kind != EntityKind::Terrain) continue;
                const u64 g = ensure_entity_guid(e);
                const auto tr_it = terrain_runtimes_.find(g);
                if (tr_it != terrain_runtimes_.end() && !tr_it->second.hf.empty()) {
                    terrains.push_back({g, &tr_it->second.hf});
                }
            }
            if (!terrains.empty()) {
                guerrilla::scnio::Writer w;
                w.u32v(static_cast<u32>(terrains.size()));
                std::vector<u8> blob;
                for (const auto& [g, hf] : terrains) {
                    blob.clear();
                    hf->serialize(blob);
                    w.u64v(g);
                    w.u32v(static_cast<u32>(blob.size()));
                    if (!blob.empty()) w.raw(blob.data(), blob.size());
                }
                guerrilla::scnio::Chunk c;
                c.tag = guerrilla::scnio::kTagTerrains;
                c.data = std::move(w.buf);
                chunks.push_back(std::move(c));
            }
        }
        {
            // ENTX: every entity field as binary key/value records, matched by GUID on load.
            guerrilla::scnio::Writer w;
            w.u32v(static_cast<u32>(entities.size()));
            for (auto& e : entities) {
                refresh_smart_overrides(e);
                if (e.kind == EntityKind::Cloth) {
                    const u64 g = ensure_entity_guid(e);
                    if (g == cloth_active_guid_) {
                        sync_cloth_props_to_entity(e);
                    } else if (const auto it = cloth_slots_.find(g); it != cloth_slots_.end()) {
                        const auto& sl = it->second;
                        auto& cp = e.cloth.get();
                        cp.saved = true;
                        cp.fabric_type = sl.fabric; cp.color_idx = sl.color; cp.grid_res = sl.grid;
                        cp.pin_mode = static_cast<u8>(sl.cfg.pin_mode); cp.horizontal = sl.cfg.horizontal;
                        cp.uv_tile = sl.uv_tile; cp.mass = sl.cfg.mass; cp.stiffness = sl.cfg.stiffness;
                        cp.bending = sl.cfg.bending; cp.damping = sl.cfg.damping; cp.pin_slack = sl.cfg.pin_slack;
                        cp.gravity_y = sl.cfg.gravity.y; cp.wind_strength = sl.cfg.wind_strength;
                        cp.wind_turbulence = sl.cfg.wind_turbulence; cp.wind_yaw_deg = sl.yaw;
                        cp.wind_pitch_deg = sl.pitch; cp.sync_scene_wind = sl.sync_scene_wind;
                        cp.self_collision = sl.cfg.self_collision; cp.strain_limiting = sl.cfg.strain_limiting;
                        cp.tethers = sl.cfg.tethers; cp.friction = sl.cfg.friction;
                    }
                }
                w.u64v(e.guid);
                w.str(e.name);
                guerrilla::scnio::RecordWriter rec;
                guerrilla::scnio::KvIO io{&rec, nullptr};
                kv_entity(io, e);
                rec.finish_into(w);
            }
            guerrilla::scnio::Chunk c;
            c.tag = guerrilla::scnio::kTagEntities;
            c.data = std::move(w.buf);
            chunks.push_back(std::move(c));
        }
        {
            // SETX: sky, colour grade, render and lens settings.
            guerrilla::scnio::Writer w;
            guerrilla::scnio::RecordWriter rec;
            guerrilla::scnio::KvIO io{&rec, nullptr};
            kv_settings(io);
            rec.finish_into(w);
            guerrilla::scnio::Chunk c;
            c.tag = guerrilla::scnio::kTagSettings;
            c.data = std::move(w.buf);
            chunks.push_back(std::move(c));
        }
        {
            guerrilla::scnio::Writer w;
            w.str("NOVA Studio");
            w.u64v(static_cast<u64>(std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()));
            w.u32v(static_cast<u32>(entities.size()));
            guerrilla::scnio::Chunk c;
            c.tag = guerrilla::scnio::kTagInfo;
            c.data = std::move(w.buf);
            chunks.push_back(std::move(c));
        }
        std::string err;
        if (!guerrilla::scnio::write_file_atomic(path, chunks, err)) {
            toast("Save failed: " + filename_utf8(path) + " (" + err + ")");
            return false;
        }
        if (autosave) return true;
        const bool upgraded = !current_scene_path.empty() && current_scene_path != path &&
                              nscene_path_for(current_scene_path) == path;
        current_scene_path = path;
        scene_dirty = false;
        conversion_pending_save_ = false;
        if (upgraded && project_active && !project_startup_scene_.empty() &&
            nscene_path_for(std::filesystem::path(project_startup_scene_)).filename() == path.filename()) {
            // the project's startup scene was an old .nova.json: point the project at the new .nscene
            project_startup_scene_ = path_generic_utf8(nscene_path_for(std::filesystem::path(project_startup_scene_)));
            (void)write_project_manifest();
        }
        toast(std::format("Saved {}  ({} entities, {} meshes)", filename_utf8(path), entities.size(), n_meshes));
        return true;
    }

    // Load or update a .nova.mat.json PBR Material Asset onto the GPU (with zero-duplicate texture & material caching!)
    renderer::MaterialId load_or_update_material_asset(const std::filesystem::path& abs_mat,
                                                       renderer::WorldRenderer& world,
                                                       std::string& out_rel_path,
                                                       f32& out_pom,
                                                       f32& out_uv_tile,
                                                       f32& out_transmission) {
        ensure_vfs_initialized();
        std::error_code ec;
        const auto rel = std::filesystem::relative(abs_mat, asset_vfs_.root(), ec);
        out_rel_path = (!ec && !rel.empty()) ? rel.generic_string() : abs_mat.filename().generic_string();
        out_pom = 0.0f;
        out_uv_tile = 1.0f;
        out_transmission = 0.0f;

        std::ifstream f(abs_mat, std::ios::binary);
        if (!f) return {};
        const std::string txt((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

        auto parse_num = [&](std::string_view key, f32& out) {
            const std::string pat = "\"" + std::string(key) + "\"";
            const usize pos = txt.find(pat);
            if (pos == std::string::npos) return;
            const usize col = txt.find(':', pos + pat.size());
            if (col == std::string::npos) return;
            const char* s = txt.c_str() + col + 1;
            char* ep = nullptr;
            const f32 v = std::strtof(s, &ep);
            if (ep != s && std::isfinite(v)) out = v;
        };
        auto parse_v3 = [&](std::string_view key, Vec3& out, f32 max_v = 100.0f) {
            const std::string pat = "\"" + std::string(key) + "\"";
            const usize pos = txt.find(pat);
            if (pos == std::string::npos) return;
            const usize lb = txt.find('[', pos + pat.size());
            if (lb == std::string::npos) return;
            const char* p = txt.c_str() + lb + 1;
            char* e1 = nullptr; f32 x = std::strtof(p, &e1); if (e1 == p) return;
            const char* p2 = std::strchr(e1, ','); if (!p2) return;
            char* e2 = nullptr; f32 y = std::strtof(p2 + 1, &e2); if (e2 == p2 + 1) return;
            const char* p3 = std::strchr(e2, ','); if (!p3) return;
            char* e3 = nullptr; f32 z = std::strtof(p3 + 1, &e3); if (e3 == p3 + 1) return;
            out = {std::clamp(x, 0.0f, max_v), std::clamp(y, 0.0f, max_v), std::clamp(z, 0.0f, max_v)};
        };
        auto parse_str_after = [&](usize from, std::string_view key, std::string& out) {
            const std::string pat = "\"" + std::string(key) + "\"";
            const usize pos = txt.find(pat, from);
            if (pos == std::string::npos) return;
            const usize col = txt.find(':', pos + pat.size());
            if (col == std::string::npos) return;
            const usize q1 = txt.find('"', col + 1);
            if (q1 == std::string::npos) return;
            const usize q2 = txt.find('"', q1 + 1);
            if (q2 == std::string::npos) return;
            out = txt.substr(q1 + 1, q2 - q1 - 1);
        };

        Vec3 albedo{0.82f, 0.84f, 0.88f};
        Vec3 emissive{0.0f, 0.0f, 0.0f};
        f32 metallic = 0.0f, roughness = 0.5f, normal_scale = 1.0f, ao_strength = 1.0f;
        f32 ior = 1.50f;
        parse_v3("albedo", albedo, 1.0f);
        parse_v3("emissive", emissive, 64.0f);
        parse_num("metallic", metallic);
        parse_num("roughness", roughness);
        parse_num("normal_scale", normal_scale);
        parse_num("ao_strength", ao_strength);
        parse_num("pom_depth", out_pom);
        parse_num("uv_tile", out_uv_tile);
        parse_num("transmission", out_transmission);
        parse_num("ior", ior);

        std::array<std::string, 5> loaded_rels{};
        std::array<renderer::ImageData, 5> loaded_imgs{};
        auto load_cached_tex = [&](const std::string& tex_rel, bool srgb, usize slot) -> rhi::TextureHandle {
            if (tex_rel.empty()) return {};
            loaded_rels[slot] = tex_rel;
            const auto full = asset_vfs_.root() / std::filesystem::path(tex_rel);
            const std::string cache_key = (srgb ? "s:" : "l:") + tex_rel;
            const auto it = texture_asset_cache_.find(cache_key);
            renderer::ImageData img;
            if (renderer::load_image_file(full.string(), img)) {
                loaded_imgs[slot] = img;
                if (it != texture_asset_cache_.end()) return it->second;
                const rhi::TextureHandle th = world.upload_texture(img, srgb);
                if (th.valid()) texture_asset_cache_[cache_key] = th;
                return th;
            }
            return (it != texture_asset_cache_.end()) ? it->second : rhi::TextureHandle{};
        };

        renderer::PbrMaterial mat{};
        mat.base_color_factor = {albedo.x, albedo.y, albedo.z, 1.0f};
        mat.metallic = std::clamp(metallic, 0.0f, 1.0f);
        mat.roughness = std::clamp(roughness, 0.004f, 1.0f);
        mat.normal_scale = std::clamp(normal_scale, 0.0f, 2.0f);
        mat.occlusion_strength = std::clamp(ao_strength, 0.0f, 1.0f);
        mat.emissive_factor = emissive;
        mat.ior = std::clamp(ior, 1.0f, 2.5f);
        if (out_transmission > 0.05f) {
            mat.transmission_factor = std::clamp(out_transmission, 0.0f, 1.0f);
            mat.alpha_blend = true;
            mat.base_color_factor.w = std::clamp(1.0f - out_transmission * 0.82f, 0.12f, 1.0f);
        }

        const usize tex_pos = txt.find("\"textures\"");
        if (tex_pos != std::string::npos) {
            std::string t_alb, t_nrm, t_rgh, t_met, t_ao;
            parse_str_after(tex_pos, "albedo", t_alb);
            parse_str_after(tex_pos, "normal", t_nrm);
            parse_str_after(tex_pos, "roughness", t_rgh);
            parse_str_after(tex_pos, "metallic", t_met);
            parse_str_after(tex_pos, "ao", t_ao);
            mat.base_color = load_cached_tex(t_alb, true, 0);
            mat.normal = load_cached_tex(t_nrm, false, 1);
            mat.occlusion = load_cached_tex(t_ao, false, 4);
            // Support packed MR texture (in roughness or metallic slot)
            if (!t_rgh.empty()) mat.metallic_roughness = load_cached_tex(t_rgh, false, 2);
            if (!t_met.empty()) {
                const auto mh = load_cached_tex(t_met, false, 3);
                if (!mat.metallic_roughness.valid()) mat.metallic_roughness = mh;
            }
        }

        auto cache_cpu = [&](renderer::MaterialId id) {
            if (!id.valid()) return;
            auto& cm = mat_cpu_maps_cache_[id.id];
            std::string nm = abs_mat.stem().string();
            if (nm.ends_with(".nova.mat")) nm.resize(nm.size() - 9);
            cm.name = std::move(nm);
            for (usize k = 0; k < 5; ++k) {
                if (!loaded_imgs[k].rgba.empty()) {
                    cm.tex_rel[k] = loaded_rels[k];
                    cm.tex_img[k] = std::move(loaded_imgs[k]);
                }
            }
        };

        if (const auto it = material_asset_cache_.find(out_rel_path); it != material_asset_cache_.end() && it->second.valid()) {
            // Keep existing high-res GPU textures if this material was pre-baked at startup and has no changed disk path
            if (const auto* prev = world.get_material(it->second)) {
                if (!mat.base_color.valid())         mat.base_color = prev->base_color;
                if (!mat.normal.valid())             mat.normal = prev->normal;
                if (!mat.metallic_roughness.valid()) mat.metallic_roughness = prev->metallic_roughness;
                if (!mat.occlusion.valid())          mat.occlusion = prev->occlusion;
            }
            world.update_material(it->second, mat);
            cache_cpu(it->second);
            return it->second;
        }
        const renderer::MaterialId mid = world.add_material(mat);
        material_asset_cache_[out_rel_path] = mid;
        cache_cpu(mid);
        return mid;
    }

