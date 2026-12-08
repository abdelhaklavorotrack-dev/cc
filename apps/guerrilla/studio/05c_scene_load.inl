    bool apply_material_asset_to_entity(const std::filesystem::path& abs_mat, int target_idx,
                                        renderer::WorldRenderer& world, bool record_undo = true) {
        std::string rel_path;
        f32 pom = 0.0f, uv_t = 1.0f, trans = 0.0f;
        const renderer::MaterialId mid = load_or_update_material_asset(abs_mat, world, rel_path, pom, uv_t, trans);
        if (!mid.valid()) {
            toast("Failed to load Material: " + abs_mat.filename().string());
            return false;
        }
        if (target_idx < 0 || target_idx >= static_cast<int>(entities.size())) {
            toast("Loaded Material: " + abs_mat.filename().string() + " (select or drop on an object to apply)");
            return false;
        }
        if (record_undo) {
            push_undo("Apply Material " + abs_mat.stem().string());
        }
        auto& ent = entities[static_cast<usize>(target_idx)];
        // Native volumetric glass meshes (Crystal_Bottle / Crystal_Tumbler) use full Snell glass_rt when optical glass is assigned!
        const bool is_native_glass_mesh = (ent.mesh.id == bm_bottle_.id || ent.mesh.id == bm_cup_.id || ent.mesh.id == m_bottle_.id);
        const auto* pm_applied = world.get_material(mid);
        const f32 applied_ior = pm_applied ? pm_applied->ior : 1.50f;
        const bool is_liquid_mat = (trans >= 0.50f && applied_ior > 1.01f && applied_ior < 1.43f);
        ent.material = (trans > 0.5f && !is_liquid_mat && is_native_glass_mesh) ? renderer::MaterialId{} : mid;
        ent.material_path = rel_path;
        if (ent.kind == EntityKind::RigidEmitter) {
            ent.emitter->emit_material = ent.material;
            ent.emitter->emit_material_path = rel_path;
        }
        if (trans >= 0.50f) {
            // Ensure transmissive liquid / crystal glass meshes enter scene_tlas for real RT Snell refraction!
            ent.casts_shadow = true;
            // Parse optional optical extras from the material JSON so Beer-Lambert & dispersion apply immediately
            std::ifstream mf(abs_mat, std::ios::binary);
            std::string mtxt;
            if (mf) mtxt.assign((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
            auto parse_opt = [&](std::string_view key, f32& out_v) -> bool {
                const std::string pat = "\"" + std::string(key) + "\"";
                const usize pos = mtxt.find(pat);
                if (pos == std::string::npos) return false;
                const usize col = mtxt.find(':', pos + pat.size());
                if (col == std::string::npos) return false;
                const char* s = mtxt.c_str() + col + 1;
                char* end = nullptr;
                const f32 v = std::strtof(s, &end);
                if (end != s) { out_v = v; return true; }
                return false;
            };
            if (is_liquid_mat) {
                ui_liquid_ior_ = std::clamp(applied_ior, 1.02f, 1.42f);
                if (pm_applied) {
                    ui_tint_ = {pm_applied->base_color_factor.x,
                                pm_applied->base_color_factor.y,
                                pm_applied->base_color_factor.z};
                }
                f32 liq_abs = 1.35f;
                (void)parse_opt("liquid_absorption", liq_abs);
                ui_liquid_abs_ = std::clamp(liq_abs, 0.05f, 8.0f);
            } else {
                ui_glass_ior_ = std::clamp(applied_ior, 1.02f, 2.45f);
                if (pm_applied) ui_glass_rough_ = std::clamp(pm_applied->roughness, 0.002f, 0.35f);
                f32 g_disp = ui_glass_disp_;
                if (parse_opt("glass_dispersion", g_disp)) ui_glass_disp_ = std::clamp(g_disp, 0.0f, 0.25f);
                f32 g_abs = ui_glass_abs_;
                if (parse_opt("glass_absorption", g_abs)) ui_glass_abs_ = std::clamp(g_abs, 0.0f, 2.0f);
            }
        }
        if (pom > 0.0f) ent.pom_depth = pom;
        scene_dirty = true;
        world.invalidate_shadows();
        std::string clean_name = abs_mat.stem().string();
        if (clean_name.ends_with(".nova.mat")) clean_name.resize(clean_name.size() - 9);
        if (record_undo) {
            toast("Applied Material '" + clean_name + "' -> " + ent.name);
        }
        return true;
    }

    // Load a saved .nova.json scene (restoring transforms, visibility, locks, sky, and auto-reimporting external .glb models!)
    bool load_scene_json(const std::filesystem::path& req_path, renderer::WorldRenderer& world) {
        // Prefer a newer .nscene next to an old .nova.json (the scene was upgraded by a later save).
        std::filesystem::path path = req_path;
        {
            std::error_code ec;
            const auto alt = nscene_path_for(req_path);
            if (alt != req_path && std::filesystem::exists(alt, ec) &&
                (!std::filesystem::exists(req_path, ec) ||
                 std::filesystem::last_write_time(alt, ec) >= std::filesystem::last_write_time(req_path, ec))) {
                path = alt;
            }
        }
        std::string text;
        pending_pmesh_.clear();
        pending_pmesh_guid_.clear();
        pending_entx_.clear();
        pending_terrains_.clear();
        clear_terrain_runtimes();
        entx_blob_.clear();
        setx_blob_.clear();
        if (guerrilla::scnio::is_container(path)) {
            std::vector<guerrilla::scnio::Chunk> chunks;
            std::string err;
            bool used_backup = false;
            if (!guerrilla::scnio::read_file(path, chunks, err, used_backup)) {
                toast("Open failed: " + filename_utf8(path) + " (" + err + ")");
                return false;
            }
            if (used_backup) toast("Scene file was damaged - recovered from the previous save (.bak)");
            if (const auto* c = guerrilla::scnio::find_chunk(chunks, guerrilla::scnio::kTagSceneGraph)) {
                text.assign(c->data.begin(), c->data.end());
            }
            if (const auto* c = guerrilla::scnio::find_chunk(chunks, guerrilla::scnio::kTagEntities)) {
                entx_blob_ = c->data; // records point into this buffer until every (async) entity is restored
                guerrilla::scnio::Reader r{entx_blob_.data(), entx_blob_.size()};
                const u32 n = r.u32v();
                for (u32 i = 0; i < n && r.ok; ++i) {
                    const u64 g = r.u64v();
                    (void)r.str(); // name (diagnostics only)
                    guerrilla::scnio::RecordReader rec;
                    if (!rec.parse(r)) break;
                    if (g != 0) pending_entx_[g] = std::move(rec);
                }
            }
            if (const auto* c = guerrilla::scnio::find_chunk(chunks, guerrilla::scnio::kTagSettings)) {
                setx_blob_ = c->data;
            }
            if (const auto* c = guerrilla::scnio::find_chunk(chunks, guerrilla::scnio::kTagPolyMeshes)) {
                std::vector<u64> pm_guids; // PMGD (newer files): owner GUID per record
                if (const auto* gc = guerrilla::scnio::find_chunk(chunks, guerrilla::scnio::kTagPolyGuids)) {
                    guerrilla::scnio::Reader gr{gc->data.data(), gc->data.size()};
                    const u32 gn = gr.u32v();
                    if (gr.count_ok(gn, 8)) {
                        pm_guids.resize(gn);
                        for (auto& g : pm_guids) g = gr.u64v();
                        if (!gr.ok) pm_guids.clear();
                    }
                }
                guerrilla::scnio::Reader r{c->data.data(), c->data.size()};
                const u32 n = r.u32v();
                for (u32 i = 0; i < n && r.ok; ++i) {
                    PendingPolyMesh pm;
                    const std::string nm = r.str();
                    const u32 ns = r.u32v();
                    if (!r.count_ok(ns, 16)) break;
                    pm.slot_colors.resize(ns);
                    for (auto& sc4 : pm.slot_colors) sc4 = r.vec4();
                    if (!guerrilla::scnio::read_poly_mesh(r, pm.mesh)) break;
                    const u64 owner = i < pm_guids.size() ? pm_guids[i] : 0u;
                    if (owner != 0u && !pending_pmesh_guid_.contains(owner)) pending_pmesh_guid_[owner] = std::move(pm);
                    else pending_pmesh_[nm].push_back(std::move(pm));
                }
            }
            if (const auto* c = guerrilla::scnio::find_chunk(chunks, guerrilla::scnio::kTagTerrains)) {
                guerrilla::scnio::Reader r{c->data.data(), c->data.size()};
                const u32 n = r.u32v();
                for (u32 i = 0; i < n && r.ok; ++i) {
                    const u64 g = r.u64v();
                    const u32 sz = r.u32v();
                    if (!r.count_ok(sz, 1u) || sz > (64u * 1024u * 1024u)) break;
                    std::vector<u8> blob(sz);
                    if (sz > 0 && !r.take(blob.data(), sz)) break;
                    if (g != 0u) pending_terrains_[g] = std::move(blob);
                }
            }
        } else {
            std::ifstream f(path, std::ios::binary);
            if (!f) {
                toast("Open failed: " + filename_utf8(path));
                return false;
            }
            std::stringstream ss;
            ss << f.rdbuf();
            text = ss.str();
        }
        {
            // Animation block is stored after the entities array; restore it, then hide it from the line parser below.
            anim_load_block(text);
            const usize ap = text.find("\n  \"animation\":");
            if (ap != std::string::npos) text.resize(ap);
        }

        auto skip_ws = [](const std::string& s, usize p) -> usize {
            while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
            return p;
        };
        auto find_str = [&](const std::string& line, std::string_view key, std::string& out) -> bool {
            const std::string pat = std::format("\"{}\":", key);
            const usize pos = line.find(pat);
            if (pos == std::string::npos) return false;
            usize i = skip_ws(line, pos + pat.size());
            if (i >= line.size() || line[i] != '"') return false;
            ++i;
            out.clear();
            while (i < line.size() && line[i] != '"') {
                if (line[i] == '\\' && i + 1 < line.size()) ++i;
                out.push_back(line[i++]);
            }
            return true;
        };
        auto find_bool = [&](const std::string& line, std::string_view key, bool& out) -> bool {
            const std::string pat = std::format("\"{}\":", key);
            const usize pos = line.find(pat);
            if (pos == std::string::npos) return false;
            const usize i = skip_ws(line, pos + pat.size());
            if (i + 4 <= line.size() && line.compare(i, 4, "true") == 0) {
                out = true;
                return true;
            }
            if (i + 5 <= line.size() && line.compare(i, 5, "false") == 0) {
                out = false;
                return true;
            }
            return false;
        };
        auto find_num = [&](const std::string& line, std::string_view key, f64& out) -> bool {
            const std::string pat = std::format("\"{}\":", key);
            const usize pos = line.find(pat);
            if (pos == std::string::npos) return false;
            const usize i = skip_ws(line, pos + pat.size());
            char* endp = nullptr;
            out = std::strtod(line.c_str() + i, &endp);
            return endp != line.c_str() + i;
        };
        auto find_u64 = [&](const std::string& line, std::string_view key, u64& out) -> bool {
            const std::string pat = std::format("\"{}\":", key);
            const usize pos = line.find(pat);
            if (pos == std::string::npos) return false;
            const usize i = skip_ws(line, pos + pat.size());
            char* endp = nullptr;
            out = std::strtoull(line.c_str() + i, &endp, 10);
            return endp != line.c_str() + i;
        };
        auto find_vec2 = [&](const std::string& line, std::string_view key, Vec2& out) -> bool {
            const std::string pat = std::format("\"{}\":", key);
            const usize pos = line.find(pat);
            if (pos == std::string::npos) return false;
            const usize i = skip_ws(line, pos + pat.size());
            if (i >= line.size() || line[i] != '[') return false;
            f32 a = 0, b = 0;
            if (std::sscanf(line.c_str() + i + 1, "%f,%f", &a, &b) == 2) {
                out = {a, b};
                return true;
            }
            return false;
        };
        auto find_vec3 = [&](const std::string& line, std::string_view key, Vec3& out) -> bool {
            const std::string pat = std::format("\"{}\":", key);
            const usize pos = line.find(pat);
            if (pos == std::string::npos) return false;
            const usize i = skip_ws(line, pos + pat.size());
            if (i >= line.size() || line[i] != '[') return false;
            f32 a = 0, b = 0, c = 0;
            if (std::sscanf(line.c_str() + i + 1, "%f,%f,%f", &a, &b, &c) == 3) {
                out = {a, b, c};
                return true;
            }
            return false;
        };

        bool is_blank = false, is_clay = false, is_bm = false;
        f64 sun_hr = sky.sun_hour, preset_v = sky.preset_id;
        find_bool(text, "blank_scene", is_blank);
        find_bool(text, "clay_scene", is_clay);
        find_bool(text, "benchmark_scene", is_bm);
        find_num(text, "sun_hour", sun_hr);
        find_num(text, "sky_preset", preset_v);
        f64 sun_i = sky.sun_intensity, ambient_v = sky.ambient, fog_v = sky.fog_density;
        f64 exposure_v = sky.exposure, bloom_v = sky.bloom, saturation_v = sky.saturation;
        find_num(text, "sun_intensity", sun_i);
        find_num(text, "ambient", ambient_v);
        find_num(text, "fog_density", fog_v);
        find_num(text, "exposure", exposure_v);
        find_num(text, "bloom", bloom_v);
        find_num(text, "saturation", saturation_v);
        f64 sky_gain_v = -1.0;              // -1 = absent (legacy file) -> keep preset value
        find_num(text, "sky_gain", sky_gain_v);
        std::string hdri_path_v;
        find_str(text, "hdri_path", hdri_path_v);
        f64 hdri_int_v = 1.0, hdri_rot_v = 0.0, hdri_blur_v = 0.0, hdri_bg_v = 1.0;
        find_num(text, "hdri_intensity", hdri_int_v);
        find_num(text, "hdri_rotation", hdri_rot_v);
        find_num(text, "hdri_blur", hdri_blur_v);
        find_num(text, "hdri_bg", hdri_bg_v);
        Vec3 sun_c = sky.sun_color, zenith_c = sky.sky_zenith, horizon_c = sky.sky_horizon, ground_c = sky.ground_color;
        find_vec3(text, "sun_color", sun_c);
        find_vec3(text, "sky_zenith", zenith_c);
        find_vec3(text, "sky_horizon", horizon_c);
        find_vec3(text, "ground_color", ground_c);

        sgb_reset_all_buildings();
        if (is_bm) load_shader_benchmark_scene(world);
        else if (is_clay) load_clay_gi_scene(world);
        else if (is_blank) create_new_scene(world, false);
        else load_village_scene(world);

        apply_sky_preset(std::clamp(static_cast<int>(preset_v), 0, 5));
        if (sky_gain_v > 0.0) sky.sky_gain = static_cast<f32>(sky_gain_v);
        sky.sun_hour = static_cast<f32>(sun_hr);
        sky.sun_intensity = static_cast<f32>(sun_i);
        sky.ambient = static_cast<f32>(ambient_v);
        sky.fog_density = static_cast<f32>(fog_v);
        sky.exposure = static_cast<f32>(exposure_v);
        sky.bloom = static_cast<f32>(bloom_v);
        sky.saturation = static_cast<f32>(saturation_v);
        sky.sun_color = sun_c;
        sky.sky_zenith = zenith_c;
        sky.sky_horizon = horizon_c;
        sky.ground_color = ground_c;
        sky.hdri_intensity = static_cast<f32>(std::clamp(hdri_int_v, 0.05, 10.0));
        sky.hdri_rotation_deg = static_cast<f32>(std::clamp(hdri_rot_v, 0.0, 360.0));
        sky.hdri_backdrop_blur = static_cast<f32>(std::clamp(hdri_blur_v, 0.0, 8.0));
        sky.hdri_bg_brightness = static_cast<f32>(std::clamp(hdri_bg_v, 0.0, 6.0));
        if (!hdri_path_v.empty()) {
            const std::filesystem::path resolved_hdri = resolve_scene_source(hdri_path_v, path);
            std::string hdri_err;
            if (world.load_hdri_environment(resolved_hdri, nullptr, &hdri_err)) {
                sky.hdri_path = hdri_path_v;
                sky.dynamic_360_sky = false;
                sky.hdri_calibration = hdri_calibration_for(world.hdri_info());
            }
        } else {
            world.clear_hdri_environment();
            sky.hdri_path.clear();
        }

        std::istringstream ls(text);
        std::string line;
        int restored = 0, queued_glbs = 0;
        std::unordered_set<std::string> queued_sources;
        while (std::getline(ls, line)) {
            if (line.find("\"name\":\"") == std::string::npos) continue;
            std::string nm, src;
            find_str(line, "name", nm);
            find_str(line, "source", src);
            bool vis = true, lck = false;
            u64 smask = ~0ull;
            Vec3 pos{0, 0, 0}, rot{0, 0, 0}, scl{1, 1, 1};
            find_bool(line, "visible", vis);
            find_bool(line, "locked", lck);
            find_u64(line, "slice_mask", smask);
            find_vec3(line, "pos", pos);
            find_vec3(line, "rot", rot);
            find_vec3(line, "scale", scl);
            Vec2 uv_tile{1.0f, 1.0f}, uv_offset{0.0f, 0.0f};
            f64 uv_rot_v = 0.0, pom_v = 0.024, native_inv_v = 1.0;
            find_vec2(line, "uv_tile", uv_tile);
            find_vec2(line, "uv_offset", uv_offset);
            find_num(line, "uv_rot", uv_rot_v);
            find_num(line, "pom", pom_v);
            find_num(line, "native_inv", native_inv_v);
            bool world_lock_v = true, two_sided_v = false, casts_shadow_v = true, collider_v = true;
            bool light_shadows_v = true, terrain_alpine_v = true;
            find_bool(line, "world_lock", world_lock_v);
            find_bool(line, "two_sided", two_sided_v);
            find_bool(line, "casts_shadow", casts_shadow_v);
            find_bool(line, "collider", collider_v);
            find_bool(line, "light_shadows", light_shadows_v);
            find_bool(line, "terrain_alpine", terrain_alpine_v);
            Vec3 light_color_v{1.0f, 0.68f, 0.32f};
            find_vec3(line, "light_color", light_color_v);
            f64 light_type_v = 0.0, light_ies_v = 0.0, light_intensity_v = 16.0, light_range_v = 16.0, light_radius_v = 0.16;
            f64 light_height_v = 0.60, light_inner_v = 22.0, light_outer_v = 44.0;
            f64 terrain_size_v = 110.0, terrain_amp_v = 16.0, terrain_freq_v = 0.032, terrain_seed_v = 42.0;
            find_num(line, "light_type", light_type_v);
            find_num(line, "light_ies", light_ies_v);
            find_num(line, "light_intensity", light_intensity_v);
            find_num(line, "light_range", light_range_v);
            find_num(line, "light_radius", light_radius_v);
            find_num(line, "light_height", light_height_v);
            find_num(line, "light_inner", light_inner_v);
            find_num(line, "light_outer", light_outer_v);
            find_num(line, "terrain_size", terrain_size_v);
            find_num(line, "terrain_amp", terrain_amp_v);
            find_num(line, "terrain_freq", terrain_freq_v);
            find_num(line, "terrain_seed", terrain_seed_v);
            std::string script_v{}, mat_asset_v{};
            u64 group_id_v = 0;
            bool script_on_v = true, script_ed_v = false;
            find_str(line, "mat_asset", mat_asset_v);
            find_u64(line, "group_id", group_id_v);
            find_str(line, "script", script_v);
            find_bool(line, "script_on", script_on_v);
            find_bool(line, "script_ed", script_ed_v);
            u64 guid_v = 0;
            find_u64(line, "guid", guid_v);
            bool smart_on_v = false, smart_destr_v = false, smart_expl_v = false, smart_inter_v = false;
            bool smart_auto_v = false, smart_lock_v = false, smart_slide_v = false, smart_cov_v = false, smart_vlt_v = false, smart_once_v = true;
            f64 smart_role_v = 0, smart_hp_v = 100.0, smart_br_v = 8.0, smart_tnt_v = 5.0, smart_tr_v = 2.8;
            f64 smart_open_v = 95.0, smart_spd_v = 3.4, smart_arc_v = 60.0, smart_rng_v = 15.0, smart_lact_v = 0, smart_dly_v = 0.0;
            u64 smart_lguid_v = 0, smart_lguid2_v = 0;
            std::string smart_prefab_v{}, smart_mtag_v{}, smart_prompt_v{"Interact"};
            find_bool(line, "smart_on", smart_on_v);
            if (smart_on_v) {
                find_num(line, "smart_role", smart_role_v);
                find_str(line, "smart_prefab", smart_prefab_v);
                find_str(line, "smart_mtag", smart_mtag_v);
                find_num(line, "smart_hp", smart_hp_v);
                find_bool(line, "smart_destr", smart_destr_v);
                find_bool(line, "smart_expl", smart_expl_v);
                find_num(line, "smart_br", smart_br_v);
                find_num(line, "smart_tnt", smart_tnt_v);
                find_bool(line, "smart_inter", smart_inter_v);
                find_str(line, "smart_prompt", smart_prompt_v);
                find_num(line, "smart_tr", smart_tr_v);
                find_bool(line, "smart_auto", smart_auto_v);
                find_bool(line, "smart_lock", smart_lock_v);
                find_bool(line, "smart_slide", smart_slide_v);
                find_num(line, "smart_open", smart_open_v);
                find_num(line, "smart_spd", smart_spd_v);
                find_bool(line, "smart_cov", smart_cov_v);
                find_bool(line, "smart_vlt", smart_vlt_v);
                find_num(line, "smart_arc", smart_arc_v);
                find_num(line, "smart_rng", smart_rng_v);
                find_u64(line, "smart_lguid", smart_lguid_v);
                find_u64(line, "smart_lguid2", smart_lguid2_v);
                find_num(line, "smart_lact", smart_lact_v);
                find_num(line, "smart_dly", smart_dly_v);
                find_bool(line, "smart_once", smart_once_v);
            }

            // Match existing built-in / benchmark entity by name first (each entity claimed once, so duplicate
            // names restore onto different objects instead of all landing on the first one).
            // Order: same GUID and same name, then same name (older files), then same GUID (renamed built-in).
            CraftEntity* found = nullptr;
            if (guid_v != 0u) {
                for (usize ei = 0; ei < entities.size(); ++ei) {
                    if (entities[ei].guid == guid_v && entities[ei].name == nm && !claimed_load_.contains(ei)) {
                        found = &entities[ei];
                        break;
                    }
                }
            }
            for (usize ei = 0; !found && ei < entities.size(); ++ei) {
                if (entities[ei].name == nm && !claimed_load_.contains(ei)) { found = &entities[ei]; break; }
            }
            if (!found && guid_v != 0u) {
                // Renamed built-in: same GUID and same kind (the kind guard keeps a coincidental GUID from another
                // template scene from landing on an unrelated object).
                f64 saved_kind_v = -1;
                find_num(line, "kind", saved_kind_v);
                for (usize ei = 0; ei < entities.size(); ++ei) {
                    if (entities[ei].guid == guid_v && !claimed_load_.contains(ei) &&
                        static_cast<int>(entities[ei].kind) == static_cast<int>(saved_kind_v)) {
                        found = &entities[ei];
                        break;
                    }
                }
            }
            // Saved editable mesh (.nscene PMSH): restore the exact edited geometry instead of the original asset.
            // Matched by the owner GUID (PMGD) when the file has it, by name otherwise.
            std::optional<PendingPolyMesh> pm_rec;
            if (guid_v != 0u) {
                if (auto git = pending_pmesh_guid_.find(guid_v); git != pending_pmesh_guid_.end()) {
                    pm_rec = std::move(git->second);
                    pending_pmesh_guid_.erase(git);
                }
            }
            if (!pm_rec) {
                if (auto pit = pending_pmesh_.find(nm); pit != pending_pmesh_.end() && !pit->second.empty()) {
                    pm_rec = std::move(pit->second.front());
                    pit->second.erase(pit->second.begin());
                }
            }
            if (pm_rec) {
                PendingPolyMesh rec = std::move(*pm_rec);
                if (found && !found->poly_mesh.has_value()) found = nullptr; // a non-editable namesake: spawn our own
                if (!found) {
                    const int pidx = spawn_editable_poly(world, nm, std::move(rec.mesh), pos);
                    if (pidx >= 0) { found = &entities[static_cast<usize>(pidx)]; found->name = nm; }
                } else {
                    found->poly_mesh = std::move(rec.mesh);
                }
                if (found) {
                    if (!rec.slot_colors.empty()) {
                        found->poly_slot_colors = std::move(rec.slot_colors);
                        found->poly_slot_meshes.clear();
                        found->poly_slot_materials.clear();
                        if (found->poly_slot_colors[0].w > 1.5f) found->material = renderer::MaterialId{}; // procedural id
                    }
                    found->vgeo = {};
                    found->poly_mesh->compute_bounds(found->local_center, found->half_extents);
                    sync_poly_mesh_to_gpu(*found, world);
                }
            }

            // External or newly placed .glb/.gltf instance -> re-queue cleanly (supports multiple instances of same .glb!)
            const std::string dedup_key = (group_id_v != 0)
                ? (src + "#g" + std::to_string(group_id_v))
                : (src + "#n" + nm + std::format("@{:.2f},{:.2f},{:.2f}", pos.x, pos.y, pos.z));
            if (!found && !src.empty() && queued_sources.insert(dedup_key).second) {
                std::error_code ec;
                std::filesystem::path sp = resolve_scene_source(src, path);
                if (std::filesystem::exists(sp, ec)) {
                    if (project_active) sp = project_asset_path(sp);
                    QueuedImport qi;
                    qi.path = sp;
                    qi.spawn_pos = pos;
                    qi.scale_mode = import_scale_mode;
                    qi.has_saved_state = true;
                    qi.saved_rot = rot;
                    qi.saved_scale = scl;
                    qi.saved_visible = vis;
                    qi.saved_locked = lck;
                    qi.saved_slice_mask = smask;
                    qi.saved_uv_tile = uv_tile;
                    qi.saved_uv_offset = uv_offset;
                    qi.saved_uv_rotation = static_cast<f32>(uv_rot_v);
                    qi.saved_pom = static_cast<f32>(pom_v);
                    qi.saved_native_inv = static_cast<f32>(native_inv_v);
                    qi.saved_world_lock = world_lock_v;
                    qi.saved_two_sided = two_sided_v;
                    qi.saved_casts_shadow = casts_shadow_v;
                    qi.saved_collider = collider_v;
                    qi.saved_script_path = script_v;
                    qi.saved_script_enabled = script_on_v;
                    qi.saved_script_run_in_editor = script_ed_v;
                    qi.saved_guid = guid_v;
                    qi.saved_name = nm;
                    if (smart_on_v) {
                        qi.saved_smart.enabled = true;
                        qi.saved_smart.role = static_cast<SmartActorRole>(static_cast<int>(smart_role_v));
                        qi.saved_smart.prefab_path = smart_prefab_v;
                        qi.saved_smart.mesh_tag = smart_mtag_v;
                        qi.saved_smart.max_health = static_cast<f32>(smart_hp_v);
                        qi.saved_smart.health = qi.saved_smart.max_health;
                        qi.saved_smart.destructible = smart_destr_v;
                        qi.saved_smart.explosive = smart_expl_v;
                        qi.saved_smart.blast_radius = static_cast<f32>(smart_br_v);
                        qi.saved_smart.blast_tnt_kg = static_cast<f32>(smart_tnt_v);
                        qi.saved_smart.interactable = smart_inter_v;
                        qi.saved_smart.interact_prompt = smart_prompt_v;
                        qi.saved_smart.trigger_radius = static_cast<f32>(smart_tr_v);
                        qi.saved_smart.auto_trigger = smart_auto_v;
                        qi.saved_smart.locked_actor = smart_lock_v;
                        qi.saved_smart.door_sliding = smart_slide_v;
                        qi.saved_smart.open_amount = static_cast<f32>(smart_open_v);
                        qi.saved_smart.open_speed = static_cast<f32>(smart_spd_v);
                        qi.saved_smart.ai_cover_slot = smart_cov_v;
                        qi.saved_smart.vaultable = smart_vlt_v;
                        qi.saved_smart.scan_arc_deg = static_cast<f32>(smart_arc_v);
                        qi.saved_smart.scan_range = static_cast<f32>(smart_rng_v);
                        qi.saved_smart.link_target_guid = smart_lguid_v;
                        qi.saved_smart.link_target_guid_2 = smart_lguid2_v;
                        qi.saved_smart.link_action = static_cast<SmartLinkAction>(static_cast<int>(smart_lact_v));
                        qi.saved_smart.signal_delay_sec = static_cast<f32>(smart_dly_v);
                        qi.saved_smart.trigger_one_shot = smart_once_v;
                    }
                    import_queue_.push_back(std::move(qi));
                    if (!import_job_) start_next_async_import();
                    ++queued_glbs;
                }
                continue;
            }
            if (!found) {
                // SGB buildings & their sconce lights are rebuilt cleanly from "sgb_buildings" below (avoid duplicates!)
                if (nm.rfind("SGB_", 0) == 0) continue;
                f64 kind_v = 0;
                find_num(line, "kind", kind_v);
                const auto k = static_cast<EntityKind>(static_cast<int>(kind_v));
                int idx = -1;
                if (k == EntityKind::Cloth) idx = spawn_cloth(world, pos);
                else if (k == EntityKind::Plane) idx = spawn_plane(world, pos);
                else if (k == EntityKind::Terrain) idx = spawn_terrain(world, pos);
                else if (k == EntityKind::PointLight) idx = spawn_point_light(world, pos);
                else if (k == EntityKind::Water) idx = spawn_water(world, pos);
                else if (k == EntityKind::DestructibleWall) idx = spawn_destructible_wall(world, pos);
                else if (k == EntityKind::CineCamera) idx = spawn_cine_camera(world, pos, rot);
                else if (k == EntityKind::PlayerPawn) idx = spawn_player_pawn(world, pos, rot.y);
                else if (k == EntityKind::GridBox) idx = spawn_grid_box(world, pos, grid_box_studio_.cfg);
                else if (k == EntityKind::RigidEmitter) idx = spawn_rigid_emitter(world, pos);
                else if (k == EntityKind::Disintegrator) idx = spawn_disintegrator(world, pos, "NOVA");
                if (idx >= 0) {
                    found = &entities[static_cast<usize>(idx)];
                    found->name = nm;
                }
            }
            if (!found && smart_on_v && !smart_mtag_v.empty()) {
                CraftEntity se{};
                se.name = nm;
                f64 kind_v = 0;
                find_num(line, "kind", kind_v);
                se.kind = static_cast<EntityKind>(static_cast<int>(kind_v));
                configure_smart_actor_preset(se, static_cast<SmartActorRole>(static_cast<int>(smart_role_v)), world);
                assign_mesh_from_tag(se, smart_mtag_v, world);
                entities.push_back(std::move(se));
                found = &entities.back();
            }
            if (found) {
                found->position = pos;
                found->rotation_deg = rot;
                found->scale = scl;
                found->visible = vis;
                found->locked = lck;
                found->vgeo_slice_mask = smask;
                found->uv_tile = uv_tile;
                found->uv_offset = uv_offset;
                found->uv_rotation_deg = static_cast<f32>(uv_rot_v);
                if (!mat_asset_v.empty() && mat_asset_v != found->material_path) {
                    (void)apply_material_asset_to_entity(asset_vfs_.root() / std::filesystem::path(mat_asset_v),
                                                         static_cast<int>(found - entities.data()), world, false);
                }
                found->pom_depth = static_cast<f32>(pom_v);
                found->world_lock_uv = world_lock_v;
                found->native_scale_inv = static_cast<f32>(native_inv_v);
                found->two_sided = two_sided_v;
                found->casts_shadow = casts_shadow_v;
                found->has_collider = collider_v;
                found->light->type = static_cast<renderer::LightType>(static_cast<int>(light_type_v));
                found->light->ies = static_cast<renderer::IesProfile>(static_cast<int>(light_ies_v));
                found->light->color = light_color_v;
                found->light->intensity = static_cast<f32>(light_intensity_v);
                found->script_path = script_v;
                found->script_enabled = script_on_v;
                found->script_run_in_editor = script_ed_v;
                found->light->range = static_cast<f32>(light_range_v);
                found->light->radius = static_cast<f32>(light_radius_v);
                found->light->height = static_cast<f32>(light_height_v);
                found->light->inner_deg = static_cast<f32>(light_inner_v);
                found->light->outer_deg = static_cast<f32>(light_outer_v);
                found->light->shadows = light_shadows_v;
                found->terrain->size = static_cast<f32>(terrain_size_v);
                found->terrain->amp = static_cast<f32>(terrain_amp_v);
                found->terrain->freq = static_cast<f32>(terrain_freq_v);
                found->terrain->seed = static_cast<f32>(terrain_seed_v);
                found->terrain->alpine_shader = terrain_alpine_v;
                found->terrain->shader_mode = terrain_alpine_v ? world::TerrainShaderMode::PaintedBiome
                                                              : world::TerrainShaderMode::PbrMaterial;
                if (found->kind == EntityKind::Terrain) {
                    adopt_saved_guid(*found, guid_v);
                    const auto pt = pending_terrains_.find(found->guid);
                    if (pt != pending_terrains_.end()) {
                        TerrainRuntime tr{};
                        if (tr.hf.deserialize(pt->second)) {
                            terrain_runtimes_[found->guid] = std::move(tr);
                            rebuild_terrain_mesh(world, *found, true);
                        } else {
                            (void)ensure_terrain_runtime(world, *found);
                        }
                        pending_terrains_.erase(pt);
                    } else {
                        (void)ensure_terrain_runtime(world, *found);
                    }
                }
                if (smart_on_v) {
                    found->smart->enabled = true;
                    found->smart->role = static_cast<SmartActorRole>(static_cast<int>(smart_role_v));
                    found->smart->prefab_path = smart_prefab_v;
                    found->smart->mesh_tag = smart_mtag_v;
                    found->smart->max_health = static_cast<f32>(smart_hp_v);
                    found->smart->health = found->smart->max_health;
                    found->smart->destructible = smart_destr_v;
                    found->smart->explosive = smart_expl_v;
                    found->smart->blast_radius = static_cast<f32>(smart_br_v);
                    found->smart->blast_tnt_kg = static_cast<f32>(smart_tnt_v);
                    found->smart->interactable = smart_inter_v;
                    found->smart->interact_prompt = smart_prompt_v;
                    found->smart->trigger_radius = static_cast<f32>(smart_tr_v);
                    found->smart->auto_trigger = smart_auto_v;
                    found->smart->locked_actor = smart_lock_v;
                    found->smart->door_sliding = smart_slide_v;
                    found->smart->open_amount = static_cast<f32>(smart_open_v);
                    found->smart->open_speed = static_cast<f32>(smart_spd_v);
                    found->smart->ai_cover_slot = smart_cov_v;
                    found->smart->vaultable = smart_vlt_v;
                    found->smart->scan_arc_deg = static_cast<f32>(smart_arc_v);
                    found->smart->scan_range = static_cast<f32>(smart_rng_v);
                    found->smart->link_target_guid = smart_lguid_v;
                    found->smart->link_target_guid_2 = smart_lguid2_v;
                    found->smart->link_action = static_cast<SmartLinkAction>(static_cast<int>(smart_lact_v));
                    found->smart->signal_delay_sec = static_cast<f32>(smart_dly_v);
                    found->smart->trigger_one_shot = smart_once_v;
                    found->smart->destroyed = false;
                    found->smart->rest_captured = false;
                }
                adopt_saved_guid(*found, guid_v);
                claimed_load_.insert(static_cast<usize>(found - entities.data()));
                ++restored;
            }
        }
        // Restore saved Smart Contextual Buildings (SGB) with exact footprints, openings, props & lights!
        {
            std::istringstream bs(text);
            std::string bline;
            int sgb_count = 0;
            while (std::getline(bs, bline)) {
                if (bline.find("\"sgb_building\"") == std::string::npos) continue;
                if (sgb_count > 0) {
                    sgb_finalize_and_new(false);
                }
                renderer::BuildingBlueprint bp{};
                f64 v = 0.0;
                if (find_num(bline, "base_y", v)) bp.base_y = static_cast<f32>(v);
                find_bool(bline, "closed", bp.closed);
                if (find_num(bline, "wh", v)) bp.cfg.wall_height = static_cast<f32>(v);
                if (find_num(bline, "wt", v)) bp.cfg.wall_thickness = static_cast<f32>(v);
                if (find_num(bline, "fh", v)) bp.cfg.foundation_height = static_cast<f32>(v);
                if (find_num(bline, "fo", v)) bp.cfg.foundation_outset = static_cast<f32>(v);
                if (find_num(bline, "rt", v)) bp.cfg.roof_thickness = static_cast<f32>(v);
                if (find_num(bline, "ro", v)) bp.cfg.roof_overhang = static_cast<f32>(v);
                if (find_num(bline, "style", v)) bp.cfg.style = static_cast<renderer::BuildingStyle>(static_cast<u8>(v));
                find_bool(bline, "sf", bp.cfg.show_foundations);
                find_bool(bline, "sw", bp.cfg.show_walls);
                find_bool(bline, "so", bp.cfg.show_openings);
                find_bool(bline, "sr", bp.cfg.show_roof);
                find_bool(bline, "sp", bp.cfg.show_props);
                if (find_num(bline, "fl", v)) bp.cfg.floors = static_cast<u32>(std::clamp(v, 1.0, 12.0));
                if (find_num(bline, "rk", v)) bp.cfg.roof_kind = static_cast<renderer::RoofKind>(static_cast<u8>(std::clamp(v, 0.0, 2.0)));
                if (find_num(bline, "rp", v)) bp.cfg.roof_pitch_deg = static_cast<f32>(v);

                auto extract_arr = [&](std::string_view key) -> std::string {
                    const std::string pat = std::format("\"{}\":[", key);
                    const usize p0 = bline.find(pat);
                    if (p0 == std::string::npos) return {};
                    usize i = p0 + pat.size();
                    int depth = 1;
                    const usize start = i;
                    while (i < bline.size() && depth > 0) {
                        if (bline[i] == '[') ++depth;
                        else if (bline[i] == ']') --depth;
                        ++i;
                    }
                    return (depth == 0 && i > start) ? bline.substr(start, i - start - 1) : std::string{};
                };

                const std::string n_str = extract_arr("nodes");
                for (usize p = 0; (p = n_str.find('[', p)) != std::string::npos; ++p) {
                    f32 nx = 0, nz = 0;
                    if (std::sscanf(n_str.c_str() + p + 1, "%f,%f", &nx, &nz) == 2) {
                        bp.nodes.push_back({nx, nz});
                    }
                }
                const std::string o_str = extract_arr("openings");
                for (usize p = 0; (p = o_str.find('[', p)) != std::string::npos; ++p) {
                    u32 wi = 0, ofl = 0; int ok = 0; f32 uc = 0.5f, vb = 0.9f, ow = 1.5f, oh = 1.35f;
                    const int got = std::sscanf(o_str.c_str() + p + 1, "%u,%d,%f,%f,%f,%f,%u", &wi, &ok, &uc, &vb, &ow, &oh, &ofl);
                    if (got >= 6) { // 7th value (storey) is optional: older scenes have single-storey buildings
                        bp.openings.push_back({wi, static_cast<renderer::OpeningKind>(ok), uc, vb, ow, oh, got >= 7 ? ofl : 0u});
                    }
                }
                const std::string p_str = extract_arr("props");
                for (usize p = 0; (p = p_str.find('[', p)) != std::string::npos; ++p) {
                    u32 wi = 0; int pk = 0;
                    f32 uc = 0.5f, vh = 0.0f, px = 0, py = 0, pz = 0, nx = 0, ny = 0, nz = 1, pl = 1.0f;
                    if (std::sscanf(p_str.c_str() + p + 1, "%u,%d,%f,%f,%f,%f,%f,%f,%f,%f,%f",
                                    &wi, &pk, &uc, &vh, &px, &py, &pz, &nx, &ny, &nz, &pl) == 11) {
                        bp.props.push_back({wi, static_cast<renderer::BuildingPropKind>(pk), uc, vh,
                                            {px, py, pz}, {nx, ny, nz}, pl});
                    }
                }
                if (!bp.nodes.empty()) {
                    sgb_bp_ = std::move(bp);
                    sgb_rebuild_building(world);
                    ++sgb_count;
                    ++restored;
                }
            }
        }
        // .nscene: full binary records override the compact scene-graph values (physics, lens, pawn, ...).
        for (usize ei = 0; ei < entities.size(); ++ei) apply_entx_record(static_cast<int>(ei), world);
        // Per-level settings that older scenes do not carry start from their defaults, not the last level's.
        level_music_path_.clear();
        level_music_volume_ = 0.8f;
        if (!setx_blob_.empty()) {
            const std::string prev_pawn_asset = pawn_sys_.asset_path;
            guerrilla::scnio::Reader r{setx_blob_.data(), setx_blob_.size()};
            guerrilla::scnio::RecordReader rec;
            if (rec.parse(r)) {
                guerrilla::scnio::KvIO io{nullptr, &rec};
                kv_settings(io);
            }
            if (!pawn_sys_.asset_path.empty() && pawn_sys_.asset_path != prev_pawn_asset) {
                ensure_vfs_initialized();
                std::filesystem::path pp(pawn_sys_.asset_path);
                if (!pp.is_absolute()) pp = asset_vfs_.root() / pp;
                std::error_code pec;
                if (std::filesystem::exists(pp, pec)) {
                    std::string perr;
                    if (pawn_sys_.load_pawn_asset(pp, asset_vfs_.root(), &perr)) {
                        watch_blueprint_file(pp);
                        sync_pawn_character_to_gpu(world);
                    }
                }
            }
        }
        // Text scenes written by external exporters (e.g. the ASHFALL bridge) carry no SETX record, so the player
        // character comes from an optional header key: "pawn_manifest" = a locomotion manifest (same format as
        // Animations/TPS_Locomotion/tps_locomotion_manifest.json), relative to the assets root or absolute.
        if (setx_blob_.empty()) {
            std::string pawn_manifest_v;
            if (find_str(text, "pawn_manifest", pawn_manifest_v) && !pawn_manifest_v.empty()) {
                ensure_vfs_initialized();
                std::filesystem::path mp(pawn_manifest_v);
                if (!mp.is_absolute()) mp = asset_vfs_.root() / mp;
                (void)load_locomotion_pack_file(mp, world);
            }
        }
        claimed_load_.clear();
        apply_world_gravity(false);
        physics_world_dirty_ = true;
        current_scene_path = path;
        loading_scene_ = queued_glbs > 0;
        scene_dirty = false;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast(std::format("Opened {} ({} objs, {} GLB queued)", filename_utf8(path), restored, queued_glbs));
        return true;
    }

    // Import a glTF / GLB 3D asset with intact node hierarchy, clean grounding, exact bounds,
    // material-batch merging (turns 1000+ primitives into ~N material batches & BLASes),
    // 2K texture downscale cap, and streaming CPU->DEVICE_LOCAL VRAM upload!
