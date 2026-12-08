            if (ent.kind == EntityKind::CineCamera) {
                // ---- UNREAL-STYLE PLACEABLE CINE CAMERA ACTOR INSPECTOR ----
                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "Cine Camera Actor", theme.font_body * sc, col_violet);
                iy += 22 * sc;

                const bool piloting_this = (piloted_camera_entity == selected);
                const f32 cb_w = (iw - 6 * sc) * 0.56f;
                const f32 sn_w = (iw - 6 * sc) - cb_w;
                if (btn(ix, iy, cb_w, 28 * sc, piloting_this ? "Exit Pilot [ESC]" : "Pilot Camera",
                        piloting_this, piloting_this ? col_danger : col_violet, theme.font_label)) {
                    if (piloting_this) {
                        exit_cine_camera_pilot();
                    } else {
                        piloted_camera_entity = selected;
                        camera_rig.pilot_camera = false;
                        toast("Piloting " + ent.name + " - fly with RMB+WASD, ESC to park");
                    }
                }
                if (btn(ix + cb_w + 6 * sc, iy, sn_w, 28 * sc, "Snap to View", false, col_accent, theme.font_label)) {
                    push_undo();
                    const Vec3 fwd_v = math::normalize(cam.target - cam.position);
                    ent.position = cam.position;
                    ent.rotation_deg = {
                        math::degrees(std::asin(std::clamp(fwd_v.y, -0.98f, 0.98f))),
                        math::degrees(std::atan2(-fwd_v.x, -fwd_v.z)),
                        0.0f,
                    };
                    toast("Snapped " + ent.name + " to current viewport");
                }
                iy += 34 * sc;

                // Prime Lens Quick Presets
                constexpr f32 kPrimes[6] = {18.0f, 24.0f, 35.0f, 50.0f, 85.0f, 135.0f};
                const f32 pw6 = (iw - 20 * sc) / 6.0f;
                for (int pi = 0; pi < 6; ++pi) {
                    const bool p_act = std::abs(ent.camera->focal_mm - kPrimes[pi]) < 1.5f;
                    if (btn(ix + static_cast<f32>(pi) * (pw6 + 4 * sc), iy, pw6, 22 * sc,
                            std::format("{:.0f}", kPrimes[pi]), p_act, col_violet, theme.font_label)) {
                        ent.camera->focal_mm = kPrimes[pi];
                    }
                }
                iy += 28 * sc;

                slider(2401, ix, iy, iw, sh_row, "Focal Length", ent.camera->focal_mm,     14.0f, 200.0f, col_violet, "%.0f mm");
                iy += sh_row + 5 * sc;
                slider(2402, ix, iy, iw, sh_row, "Aperture",     ent.camera->aperture,      1.2f,  16.0f, col_accent, "f/%.1f");
                iy += sh_row + 5 * sc;
                slider(2403, ix, iy, iw, sh_row, "Focus Dist",   ent.camera->focus_dist,    0.5f,  60.0f, col_green,  "%.1f m");
                iy += sh_row + 5 * sc;
                slider(2404, ix, iy, iw, sh_row, "Bokeh DOF",    ent.camera->dof_strength,  0.0f,   1.0f, col_amber,  "%.2f");
                iy += sh_row + 10 * sc;
            } else if (ent.kind == EntityKind::PlayerPawn) {
                // ---- UNREAL-STYLE TPS/FPS PLAYER PAWN + BLUEPRINT STUDIO INSPECTOR ----
                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "Game Pawn (TPS / FPS)", theme.font_body * sc, renderer::kNovaStudioTheme.positive_text);
                iy += 22 * sc;

                if (btn(ix, iy, iw, 28 * sc, ">  Play From This Pawn [F5]", true, col_green, theme.font_label)) {
                    for (auto& other : entities) {
                        if (other.kind == EntityKind::PlayerPawn) other.pawn->active_spawn = false;
                    }
                    ent.pawn->active_spawn = true;
                    enter_play_mode();
                }
                iy += 33 * sc;

                if (btn(ix, iy, iw, 27 * sc, "Open Pawn Blueprint & Anim Studio", true, col_violet, theme.font_label)) {
                    open_pawn_studio(true);
                }
                iy += 32 * sc;

                if (pawn_sys_.animator.has_character()) {
                    if (cta(ix, iy, iw, 27 * sc, "Dissolve Character to Sand / Dust (FX)", {0.94f, 0.72f, 0.36f, 1.0f}, theme.font_label)) {
                        dissolve_entity_to_sand(selected, world);
                    }
                    iy += 32 * sc;
                }

                if (btn(ix, iy, iw, 25 * sc,
                        pawn_sys_.animator.has_character()
                            ? ("Character: " + pawn_sys_.animator.character_name() + "  (Smart Swap)")
                            : "+ Assign Character Model (.glb / .fbx)",
                        pawn_sys_.animator.has_character(), col_accent, theme.font_label)) {
                    const auto files = open_model_files_dialog();
                    if (!files.empty()) {
                        load_pawn_character_file(files[0], world, /*keep_existing_anims=*/true);
                    }
                }
                iy += 30 * sc;

                if (btn(ix, iy, iw, 25 * sc, "Smart Retarget Studio (A <-> T Pose)",
                        win_pawn_studio_.open && pawn_ui_.active_tab == 6, {0.25f, 0.82f, 0.96f, 1.0f}, theme.font_label)) {
                    open_smart_retarget_studio(true);
                }
                iy += 31 * sc;

                const f32 cm_w = (iw - 6 * sc) * 0.5f;
                const bool is_tps_now = gameplay::is_third_person(pawn_sys_.camera.perspective);
                if (btn(ix, iy, cm_w, 25 * sc, "1st Person (FPS)", !is_tps_now, col_accent, theme.font_label)) {
                    ent.pawn->third_person = false;
                    pawn_sys_.camera.perspective = gameplay::CameraPerspective::FirstPerson;
                }
                if (btn(ix + cm_w + 6 * sc, iy, cm_w, 25 * sc, "3rd Person (TPS)", is_tps_now, col_violet, theme.font_label)) {
                    ent.pawn->third_person = true;
                    pawn_sys_.camera.perspective = gameplay::CameraPerspective::ThirdPersonRight;
                    pawn_sys_.camera.preferred_tps = gameplay::CameraPerspective::ThirdPersonRight;
                }
                iy += 31 * sc;

                // 1-Click Gameplay Presets
                const f32 p3_w = (iw - 8 * sc) / 3.0f;
                if (btn(ix, iy, p3_w, 22 * sc, "FPS Tac", false, col_accent, theme.font_label)) {
                    pawn_sys_.apply_preset(gameplay::PawnPresetTemplate::FpsTacticalShooter);
                    ent.pawn->third_person = false;
                    toast("Pawn Preset -> FPS Tactical Shooter");
                }
                if (btn(ix + p3_w + 4 * sc, iy, p3_w, 22 * sc, "TPS Adv", false, col_violet, theme.font_label)) {
                    pawn_sys_.apply_preset(gameplay::PawnPresetTemplate::TpsActionAdventure);
                    ent.pawn->third_person = true;
                    toast("Pawn Preset -> TPS Action Adventure");
                }
                if (btn(ix + (p3_w + 4 * sc) * 2.0f, iy, p3_w, 22 * sc, "Parkour", false, col_green, theme.font_label)) {
                    pawn_sys_.apply_preset(gameplay::PawnPresetTemplate::HybridStealthParkour);
                    ent.pawn->third_person = true;
                    toast("Pawn Preset -> Hybrid Stealth Parkour");
                }
                iy += 28 * sc;

                if (btn(ix, iy, iw, 24 * sc, ent.pawn->active_spawn ? "Active Spawn Point: ON" : "Set as Active Spawn Point",
                        ent.pawn->active_spawn, col_green, theme.font_label)) {
                    for (auto& other : entities) {
                        if (other.kind == EntityKind::PlayerPawn) other.pawn->active_spawn = false;
                    }
                    ent.pawn->active_spawn = true;
                    toast("Active Player Spawn -> " + ent.name);
                }
                iy += 30 * sc;

                slider(2411, ix, iy, iw, sh_row, "Walk Speed",   pawn_sys_.movement.walk_speed,   1.5f, 12.0f, col_green,  "%.1f m/s");
                ent.pawn->walk_speed = pawn_sys_.movement.walk_speed;
                iy += sh_row + 5 * sc;
                slider(2412, ix, iy, iw, sh_row, "Sprint Speed", pawn_sys_.movement.sprint_speed, 4.0f, 20.0f, col_amber,  "%.1f m/s");
                ent.pawn->sprint_speed = pawn_sys_.movement.sprint_speed;
                iy += sh_row + 5 * sc;
                slider(2413, ix, iy, iw, sh_row, "Eye Height",   pawn_sys_.camera.fps_eye_height, 1.0f,  2.2f, col_accent, "%.2f m");
                ent.pawn->eye_height = pawn_sys_.camera.fps_eye_height;
                iy += sh_row + 5 * sc;
                slider(2414, ix, iy, iw, sh_row, "TPS Cam Dist", pawn_sys_.camera.tps_distance,   1.5f,  8.0f, col_violet, "%.1f m");
                ent.pawn->tps_distance = pawn_sys_.camera.tps_distance;
                iy += sh_row + 5 * sc;
                ui.text(ix, iy, "Play Keys: [V] FPS/TPS | [Q] Shoulder | [C] Crouch/Slide | [E] Interact", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
            } else if (ent.kind == EntityKind::PointLight) {
                // ---- LIVE 3D CLUSTERED / MEGALIGHTS RT LIGHT INSPECTOR (POINT / SPOT / RECT / IES!)
                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "Local Lights (Point / Spot / Rect / IES)", theme.font_body * sc, col_amber);
                iy += 22 * sc;

                // Light Type selector: POINT | SPOT | RECT
                const f32 lt3_w = (iw - 12 * sc) / 3.0f;
                if (btn(ix,                   iy, lt3_w, 25 * sc, "Point", ent.light->type == renderer::LightType::Point, col_amber, theme.font_label)) ent.light->type = renderer::LightType::Point;
                if (btn(ix + (lt3_w + 6*sc),  iy, lt3_w, 25 * sc, "Spot",  ent.light->type == renderer::LightType::Spot,  col_accent, theme.font_label)) ent.light->type = renderer::LightType::Spot;
                if (btn(ix + (lt3_w + 6*sc)*2,iy, lt3_w, 25 * sc, "Rect",  ent.light->type == renderer::LightType::Rect,  col_green, theme.font_label)) {
                    ent.light->type = renderer::LightType::Rect;
                    ent.light->radius = std::max(ent.light->radius, 0.85f);
                    ent.light->height = std::max(ent.light->height, 0.45f);
                }
                iy += 31 * sc;

                slider(6001, ix, iy, iw, sh_row, "Intensity (cd)", ent.light->intensity, 0.0f, 2000.0f, col_amber, "%.1f");
                iy += sh_row + 6 * sc;
                slider(6002, ix, iy, iw, sh_row, "Light Range (m)",    ent.light->range,     2.0f, 60.0f, col_accent, "%.1f");
                iy += sh_row + 6 * sc;
                slider(6006, ix, iy, iw, sh_row,
                       ent.light->type == renderer::LightType::Rect ? "Rect Half-Width (m)" : "Emitter Radius (m)",
                       ent.light->radius, 0.04f, 4.0f, col_green, "%.2f");
                iy += sh_row + 6 * sc;
                if (ent.light->type == renderer::LightType::Rect) {
                    slider(6007, ix, iy, iw, sh_row, "Rect Half-Height (m)", ent.light->height, 0.05f, 3.0f, col_green, "%.2f");
                    iy += sh_row + 6 * sc;
                } else if (ent.light->type == renderer::LightType::Spot) {
                    const f32 s2_w = (iw - 6 * sc) * 0.5f;
                    slider(6008, ix,             iy, s2_w, sh_row, "Inner", ent.light->inner_deg, 4.0f, 75.0f, col_accent, "%.0fd");
                    slider(6009, ix + s2_w + 6*sc, iy, s2_w, sh_row, "Outer", ent.light->outer_deg, std::max(ent.light->inner_deg + 2.0f, 8.0f), 86.0f, col_accent, "%.0fd");
                    iy += sh_row + 6 * sc;
                }
                slider(6003, ix,                    iy, s3_w, sh_row, "LR", ent.light->color.x, 0.0f, 1.0f, cx_col, "%.2f");
                slider(6004, ix + (s3_w + s3_gap),  iy, s3_w, sh_row, "LG", ent.light->color.y, 0.0f, 1.0f, cy_col, "%.2f");
                slider(6005, ix + (s3_w + s3_gap)*2,iy, s3_w, sh_row, "LB", ent.light->color.z, 0.0f, 1.0f, cz_col, "%.2f");
                iy += sh_row + 8 * sc;

                // 8 Physical IES Photometric Profile Buttons (2 rows x 4)
                ui.text(ix, iy, "IES Photometric Profile (LUT)", theme.font_label * sc, col_muted);
                iy += 18 * sc;
                const char* ies_names[8] = {"None", "Street", "Arch-up", "Museum", "Star", "Headlt", "Lantern", "Flood"};
                const f32 p4_w = (iw - 15 * sc) / 4.0f;
                for (int k = 0; k < 8; ++k) {
                    const f32 bx = ix + static_cast<f32>(k % 4) * (p4_w + 5 * sc);
                    const f32 by_i = iy + static_cast<f32>(k / 4) * 26 * sc;
                    const auto prof = static_cast<renderer::IesProfile>(k);
                    if (btn(bx, by_i, p4_w, 22 * sc, ies_names[k], ent.light->ies == prof, col_accent, theme.font_label)) {
                        ent.light->ies = prof;
                    }
                }
                iy += 56 * sc;

                // RT Soft Shadows Toggle + Color Presets
                if (btn(ix, iy, iw, 24 * sc, ent.light->shadows ? "Megalights RT Shadows: ON" : "Megalights RT Shadows: OFF",
                        ent.light->shadows, col_green, theme.font_label)) {
                    ent.light->shadows = !ent.light->shadows;
                }
                iy += 30 * sc;

                ui.text(ix, iy, "Light Color Presets", theme.font_label * sc, col_muted);
                iy += 18 * sc;
                if (btn(ix,                    iy, p4_w, 24 * sc, "Warm",  false, col_amber, theme.font_label)) ent.light->color = {1.0f, 0.70f, 0.34f};
                if (btn(ix + (p4_w + 5 * sc),  iy, p4_w, 24 * sc, "Torch", false, {1.0f, 0.42f, 0.14f, 1}, theme.font_label)) ent.light->color = {1.0f, 0.38f, 0.12f};
                if (btn(ix + (p4_w + 5 * sc)*2,iy, p4_w, 24 * sc, "Cyan",  false, col_accent, theme.font_label)) ent.light->color = {0.14f, 0.88f, 1.0f};
                if (btn(ix + (p4_w + 5 * sc)*3,iy, p4_w, 24 * sc, "Neon",  false, {1.0f, 0.16f, 0.62f, 1}, theme.font_label)) ent.light->color = {1.0f, 0.16f, 0.62f};
                iy += 30 * sc;
                if (btn(ix, iy, iw, 26 * sc, "Try Night Sky (See Light Glow!)", sky.preset_id == 3, {0.42f, 0.56f, 0.98f, 1}, theme.font_label)) {
                    if (world.has_hdri_environment()) world.clear_hdri_environment();
                    apply_sky_preset(sky.preset_id == 3 ? 0 : 3);
                    world.invalidate_shadows();
                    world.invalidate_contact_ao();
                }
            } else if (ent.kind == EntityKind::Water) {
                // ---- LIVE PHYSICAL WATER OPTICS (JERLOV) & WAVES INSPECTOR!
                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "Water Type (Jerlov)", theme.font_body * sc, renderer::kNovaStudioTheme.accent_text);
                iy += 20 * sc;
                if (btn(ix, iy, iw, 27 * sc,
                        ent.water_buoyancy_enabled ? "Water Buoyancy Surface: ON" : "Water Buoyancy Surface: OFF",
                        ent.water_buoyancy_enabled, col_accent, theme.font_label)) {
                    ent.water_buoyancy_enabled = !ent.water_buoyancy_enabled;
                    scene_dirty = true;
                    toast(ent.water_buoyancy_enabled ? "Water Buoyancy ON - buoyant objects will float on this surface"
                                                     : "Water Buoyancy OFF on this water surface");
                }
                iy += 32 * sc;
                // 6 Real-World Jerlov + CDOM Water Types (adjusts Turbidity, Dissolved Absorption & matching wave profile)
                const f32 p3_w = (iw - 12 * sc) / 3.0f;
                if (btn(ix,                     iy, p3_w, 25 * sc, "Pool",     false, {0.26f, 0.78f, 0.96f, 1.0f}, theme.font_label)) {
                    // Pure treated pool water: near-zero scatter, crystal-clear visibility > 3m, gentle ripples
                    water_settings = {0.016f, 3.0f, 0.25f, 10.0f, 0.08f, {0.000f, 0.000f, 0.000f}, {0.002f, 0.005f, 0.006f}};
                    gpu_ocean_enabled_ = false;
                    scene_dirty = true;
                    toast("Water Type -> POOL (Crystal Pure, >3m clear floor)");
                }
                if (btn(ix + (p3_w + 6 * sc),   iy, p3_w, 25 * sc, "Tropical", false, col_green, theme.font_label)) {
                    // Jerlov I Tropical Sea: very low scatter, turquoise blue, >30m visibility
                    water_settings = {0.14f, 11.0f, 0.55f, 18.0f, 0.35f, {0.005f, 0.002f, 0.000f}, {0.006f, 0.022f, 0.030f}};
                    studio_ocean_params_.resolution = 128u;
                    studio_ocean_params_.wind_speed = 6.2f; studio_ocean_params_.fetch_km = 60.0f; studio_ocean_params_.depth_m = 45.0f; studio_ocean_params_.swell = 0.38f; studio_ocean_params_.choppiness = 0.85f;
                    studio_ocean_params_.patch_size = {140.0f, 23.0f, 3.7f};
                    ocean_preset_idx_ = 0;
                    scene_dirty = true;
                    toast("Water Type -> TROPICAL (Jerlov I, Turquoise, >30m vis)");
                }
                if (btn(ix + (p3_w + 6 * sc)*2, iy, p3_w, 25 * sc, "Ocean",    false, col_accent, theme.font_label)) {
                    // Jerlov II-III Open Ocean: modest scatter, deep royal blue, rolling JONSWAP swells
                    water_settings = {0.38f, 16.0f, 0.95f, 25.0f, 0.65f, {0.040f, 0.045f, 0.015f}, {0.010f, 0.028f, 0.048f}};
                    gpu_ocean_enabled_ = true;
                    studio_ocean_params_.resolution = 128u;
                    studio_ocean_params_.wind_speed = 11.5f; studio_ocean_params_.fetch_km = 140.0f; studio_ocean_params_.depth_m = 200.0f; studio_ocean_params_.swell = 0.30f; studio_ocean_params_.choppiness = 1.05f;
                    studio_ocean_params_.patch_size = {180.0f, 31.0f, 4.7f};
                    ocean_preset_idx_ = 1;
                    scene_dirty = true;
                    toast("Water Type -> OPEN OCEAN (Jerlov II-III, Deep Blue + FFT)");
                }
                iy += 30 * sc;
                if (btn(ix,                     iy, p3_w, 25 * sc, "Coastal",  false, {0.18f, 0.72f, 0.58f, 1.0f}, theme.font_label)) {
                    // Jerlov 1C-5C Coastal: algae & chlorophyll blue-green, 5-10m visibility
                    water_settings = {0.22f, 10.0f, 0.72f, 20.0f, 0.50f, {0.060f, 0.035f, 0.180f}, {0.045f, 0.130f, 0.095f}};
                    studio_ocean_params_.resolution = 128u;
                    studio_ocean_params_.wind_speed = 8.5f; studio_ocean_params_.fetch_km = 40.0f; studio_ocean_params_.depth_m = 5.0f; studio_ocean_params_.swell = 0.32f; studio_ocean_params_.choppiness = 0.92f;
                    studio_ocean_params_.patch_size = {96.0f, 19.0f, 3.1f};
                    ocean_preset_idx_ = 5;
                    scene_dirty = true;
                    toast("Water Type -> COASTAL (Jerlov 1C-5C, Blue-Green, 5-10m vis)");
                }
                if (btn(ix + (p3_w + 6 * sc),   iy, p3_w, 25 * sc, "Lake",     false, {0.42f, 0.62f, 0.28f, 1.0f}, theme.font_label)) {
                    // Freshwater Lake: CDOM organic absorption of blue -> green-brown, small lake waves
                    water_settings = {0.055f, 6.0f, 0.35f, 12.0f, 0.12f, {0.120f, 0.140f, 0.520f}, {0.110f, 0.155f, 0.065f}};
                    studio_ocean_params_.resolution = 128u;
                    studio_ocean_params_.wind_speed = 5.2f; studio_ocean_params_.fetch_km = 5.0f; studio_ocean_params_.depth_m = 20.0f; studio_ocean_params_.swell = 0.18f; studio_ocean_params_.choppiness = 0.65f;
                    studio_ocean_params_.patch_size = {42.0f, 11.0f, 2.3f};
                    ocean_preset_idx_ = 4;
                    scene_dirty = true;
                    toast("Water Type -> LAKE (CDOM Green-Brown Freshwater)");
                }
                if (btn(ix + (p3_w + 6 * sc)*2, iy, p3_w, 25 * sc, "Muddy",    false, col_amber, theme.font_label)) {
                    // Muddy River / Swamp: very high sediment scatter + humic absorption, opaque brown (<1m vis)
                    water_settings = {0.040f, 5.5f, 0.28f, 8.0f, 0.18f, {0.350f, 0.550f, 1.250f}, {0.780f, 0.540f, 0.240f}};
                    gpu_ocean_enabled_ = false;
                    scene_dirty = true;
                    toast("Water Type -> MUDDY RIVER / SWAMP (High Turbidity, <1m vis)");
                }
                iy += 32 * sc;
                ui.text(ix, iy, "Wave Profile Presets", theme.font_label * sc, col_muted);
                iy += 18 * sc;
                const f32 p4_w = (iw - 18 * sc) / 4.0f;
                if (btn(ix,                    iy, p4_w, 24 * sc, "Calm",     false, col_muted,  theme.font_label)) {
                    water_settings.wave_height = 0.025f;
                    water_settings.wavelength  = 6.0f;
                    water_settings.choppiness  = 0.25f;
                    water_settings.foam        = 0.10f;
                }
                if (btn(ix + (p4_w + 6 * sc),  iy, p4_w, 24 * sc, "Tropical", false, col_green,  theme.font_label)) {
                    water_settings = {0.16f, 10.5f, 0.60f, 15.0f, 0.35f, {0.005f, 0.002f, 0.000f}, {0.006f, 0.022f, 0.030f}};
                }
                if (btn(ix + (p4_w + 6 * sc)*2,iy, p4_w, 24 * sc, "Ocean",    false, col_accent, theme.font_label)) {
                    water_settings = {0.38f, 14.0f, 0.95f, 25.0f, 0.68f, {0.040f, 0.045f, 0.015f}, {0.010f, 0.028f, 0.048f}};
                }
                if (btn(ix + (p4_w + 6 * sc)*3,iy, p4_w, 24 * sc, "Storm",    false, col_amber,  theme.font_label)) {
                    water_settings = {0.85f, 18.0f, 1.25f, 45.0f, 0.95f, {0.080f, 0.065f, 0.090f}, {0.055f, 0.095f, 0.105f}};
                }
                iy += 32 * sc;
                slider(6201, ix, iy, iw, sh_row, "Wave Height (m)",    water_settings.wave_height,        0.0f, 2.0f,   col_accent, "%.2fm");
                iy += sh_row + 6 * sc;
                slider(6202, ix, iy, iw, sh_row, "Wavelength (m)",     water_settings.wavelength,         2.0f, 40.0f,  col_accent, "%.1fm");
                iy += sh_row + 6 * sc;
                slider(6203, ix, iy, iw, sh_row, "Choppiness",         water_settings.choppiness,         0.0f, 1.5f,   col_amber,  "%.2f");
                iy += sh_row + 6 * sc;
                slider(6204, ix, iy, iw, sh_row, "Wind Angle (deg)",   water_settings.wind_direction_deg, -180.0f, 180.0f, col_green, "%.0fd");
                iy += sh_row + 6 * sc;
                slider(6205, ix, iy, iw, sh_row, "Crest Foam",         water_settings.foam,               0.0f, 1.0f,   col_green,  "%.2f");
                iy += sh_row + 12 * sc;
                ui.text(ix, iy, "Turbidity / Particles (1/m)", theme.font_label * sc, col_text);
                iy += 14 * sc;
                ui.text(ix, iy, "Suspended particles scatter & cloudiness", theme.font_caption * sc, col_muted);
                iy += 15 * sc;
                slider(6209, ix,                    iy, s3_w, sh_row, "TR", water_settings.shallow_color.x, 0.0f, 1.20f, cx_col, "%.3f");
                slider(6210, ix + (s3_w + s3_gap),  iy, s3_w, sh_row, "TG", water_settings.shallow_color.y, 0.0f, 1.20f, cy_col, "%.3f");
                slider(6211, ix + (s3_w + s3_gap)*2,iy, s3_w, sh_row, "TB", water_settings.shallow_color.z, 0.0f, 1.20f, cz_col, "%.3f");
                iy += sh_row + 10 * sc;
                ui.text(ix, iy, "Dissolved Absorption (1/m)", theme.font_label * sc, col_text);
                iy += 14 * sc;
                ui.text(ix, iy, "Extra absorption from algae, CDOM & silt", theme.font_caption * sc, col_muted);
                iy += 15 * sc;
                slider(6206, ix,                    iy, s3_w, sh_row, "AR", water_settings.deep_color.x, 0.0f, 1.50f, cx_col, "%.3f");
                slider(6207, ix + (s3_w + s3_gap),  iy, s3_w, sh_row, "AG", water_settings.deep_color.y, 0.0f, 1.50f, cy_col, "%.3f");
                slider(6208, ix + (s3_w + s3_gap)*2,iy, s3_w, sh_row, "AB", water_settings.deep_color.z, 0.0f, 1.50f, cz_col, "%.3f");
            } else if (sgb_active_ || is_sgb_entity(ent)) {
                draw_sgb_inspector_panel(ui, world, ix, iy, iw, sc,
                                         col_accent, col_green, col_amber, col_card, col_border, col_muted,
                                         btn, slider, theme);
            } else if (ent.kind == EntityKind::Cloth) {
                // ---- NOVA SMART XPBD CLOTH SIMULATION TOOL (Calibrated PBR Weave + Live Aerodynamics!)
                bind_cloth(world, ent); // the panel edits THIS cloth's own solver
                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "Cloth Simulation Tool (XPBD)", theme.font_body * sc, {0.38f, 0.84f, 1.00f, 1.0f});
                ui.text(ix + iw - 92 * sc, iy + 2 * sc,
                        std::format("{}x{} mesh", cloth_cfg.columns, cloth_cfg.rows),
                        theme.font_caption * sc, col_muted);
                iy += 22 * sc;

                bool phys_dirty = false;
                bool wind_dirty = false;
                bool slack_dirty = false;
                bool rebuild_c = false;
                const f32 p_h = 24.0f * sc;

                // 1. Smart Fabric System (Auto-Calibrates XPBD Physics + Generates 512px PBR Woven Maps!)
                ui.text(ix, iy, "Smart Fabric (Physics + PBR Weave)", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                const f32 p5_gap = 4.0f * sc;
                const f32 p5_w = (iw - p5_gap * 4.0f) * 0.20f;
                static constexpr const char* kFabricNames[5] = {"Silk", "Linen", "Velvet", "Denim", "Ripstop"};
                for (u8 fi = 0; fi < 5; ++fi) {
                    if (btn(ix + (p5_w + p5_gap) * static_cast<f32>(fi), iy, p5_w, p_h,
                            kFabricNames[fi], cloth_fabric_type_ == fi, col_accent, theme.font_caption)) {
                        apply_cloth_fabric_preset(world, ent, fi, true);
                    }
                }
                iy += p_h + 8 * sc;

                // 2. Fabric Color Tint Swatches (Instant PBR Albedo Regeneration — Zero Physics Reset!)
                ui.text(ix, iy, "Fabric Dye Color", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                static constexpr const char* kColorNames[5] = {"Pearl", "Azure", "Crimson", "Gold", "Graphite"};
                static constexpr Vec4 kSwatchCols[5] = {
                    {0.93f, 0.94f, 0.96f, 1.0f},
                    {0.34f, 0.60f, 0.92f, 1.0f},
                    {0.82f, 0.22f, 0.28f, 1.0f},
                    {0.90f, 0.76f, 0.44f, 1.0f},
                    {0.42f, 0.46f, 0.54f, 1.0f},
                };
                for (u8 ci = 0; ci < 5; ++ci) {
                    if (btn(ix + (p5_w + p5_gap) * static_cast<f32>(ci), iy, p5_w, 22 * sc,
                            kColorNames[ci], cloth_color_idx_ == ci, kSwatchCols[ci], theme.font_caption)) {
                        cloth_color_idx_ = ci;
                        ent.material = build_cloth_pbr_material(world, cloth_fabric_type_, cloth_color_idx_);
                    }
                }
                iy += 28 * sc;

                // 3. Pin Mode & Mesh Quality Row
                ui.text(ix, iy, "Pin Anchors & Orientation", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                const f32 p4_gap = 5.0f * sc;
                const f32 p4_w = (iw - p4_gap * 3.0f) * 0.25f;
                const bool is_4c   = cloth_cfg.horizontal && cloth_cfg.pin_mode == physics::ClothPinMode::FourCorners;
                const bool is_top  = !cloth_cfg.horizontal && cloth_cfg.pin_mode == physics::ClothPinMode::TopEdge;
                const bool is_flag = !cloth_cfg.horizontal && cloth_cfg.pin_mode == physics::ClothPinMode::LeftEdgeFlag;
                const bool is_free = cloth_cfg.pin_mode == physics::ClothPinMode::FreeDrop;
                if (btn(ix,                    iy, p4_w, p_h, "4 Corners", is_4c,   col_accent, theme.font_caption)) {
                    cloth_cfg.horizontal = true;
                    cloth_cfg.origin = {0.0f, 0.0f, 0.0f};
                    cloth_cfg.pin_mode = physics::ClothPinMode::FourCorners;
                    rebuild_c = true;
                }
                if (btn(ix + (p4_w + p4_gap),  iy, p4_w, p_h, "Curtain",   is_top,  col_accent, theme.font_caption)) {
                    cloth_cfg.horizontal = false;
                    cloth_cfg.origin = {-1.60f, 1.60f, 0.0f};
                    cloth_cfg.pin_mode = physics::ClothPinMode::TopEdge;
                    rebuild_c = true;
                }
                if (btn(ix + (p4_w + p4_gap)*2,iy, p4_w, p_h, "Flag Pole", is_flag, col_accent, theme.font_caption)) {
                    cloth_cfg.horizontal = false;
                    cloth_cfg.origin = {-1.60f, 1.60f, 0.0f};
                    cloth_cfg.pin_mode = physics::ClothPinMode::LeftEdgeFlag;
                    cloth_cfg.wind_strength = std::max(cloth_cfg.wind_strength, 3.8f);
                    cloth_wind_yaw_deg_ = 0.0f; cloth_wind_pitch_deg_ = 4.0f;
                    rebuild_c = true;
                }
                if (btn(ix + (p4_w + p4_gap)*3,iy, p4_w, p_h, "Free Drape",is_free, col_amber,  theme.font_caption)) {
                    cloth_cfg.horizontal = true;
                    cloth_cfg.origin = {0.0f, 0.0f, 0.0f};
                    cloth_cfg.pin_mode = physics::ClothPinMode::FreeDrop;
                    rebuild_c = true;
                }
                iy += p_h + 8 * sc;

                // Mesh Resolution Selector (32 / 44 / 60)
                const f32 p3_gap = 6.0f * sc;
                const f32 p3_w = (iw - p3_gap * 2.0f) / 3.0f;
                if (btn(ix,                   iy, p3_w, 22 * sc, "Fast 32x32",  cloth_grid_res_ == 32u, col_muted,  theme.font_caption)) { cloth_grid_res_ = 32u; rebuild_c = true; }
                if (btn(ix + (p3_w + p3_gap), iy, p3_w, 22 * sc, "High 44x44",  cloth_grid_res_ == 44u, col_green,  theme.font_caption)) { cloth_grid_res_ = 44u; rebuild_c = true; }
                if (btn(ix + (p3_w + p3_gap)*2,iy,p3_w, 22 * sc, "Ultra 60x60", cloth_grid_res_ == 60u, col_accent, theme.font_caption)) { cloth_grid_res_ = 60u; rebuild_c = true; }
                iy += 30 * sc;

                // 4. Live XPBD Physics & Surface Sliders (Unlocked ranges — NO reset on drag!)
                ui.text(ix, iy, "XPBD Cloth Physics (Live)", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                if (slider(6310, ix, iy, iw, sh_row, "Mass",      cloth_cfg.mass,      0.10f, 10.00f, col_accent, "%.2f kg")) phys_dirty = true;
                iy += sh_row + 5 * sc;
                if (slider(6311, ix, iy, iw, sh_row, "Stiffness", cloth_cfg.stiffness, 0.05f, 1.00f,  col_green,  "%.3f"))    phys_dirty = true;
                iy += sh_row + 5 * sc;
                if (slider(6312, ix, iy, iw, sh_row, "Bending",   cloth_cfg.bending,   0.00f, 1.00f,  col_amber,  "%.2f"))    phys_dirty = true;
                iy += sh_row + 5 * sc;
                if (slider(6302, ix, iy, iw, sh_row, "Air Damp",  cloth_cfg.damping,   0.001f,0.20f,  {0.72f, 0.56f, 0.98f, 1}, "%.3f")) phys_dirty = true;
                iy += sh_row + 5 * sc;
                if (slider(6316, ix, iy, iw, sh_row, "Tension / Slack", cloth_cfg.pin_slack, -0.08f, 0.22f, {0.35f, 0.86f, 0.88f, 1}, "%.3f")) slack_dirty = true;
                iy += sh_row + 5 * sc;
                if (slider(6303, ix, iy, iw, sh_row, "Gravity Y", cloth_cfg.gravity.y,-24.0f, 6.00f,  col_muted,  "%.1f"))    phys_dirty = true;
                iy += sh_row + 5 * sc;
                if (slider(6317, ix, iy, iw, sh_row, "Weave Tile",cloth_uv_tile_,      1.0f, 16.0f,   col_amber,  "%.1fx")) {
                    ent.uv_tile = {cloth_uv_tile_, cloth_uv_tile_};
                }
                iy += sh_row + 10 * sc;

                // 5. Interactive 2D Wind Vector Field & Compass Widget
                ui.text(ix, iy, "Wind Vector Field (Drag to Steer)", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                const f32 pad_h = 104.0f * sc;
                const bool pad_hov = mx >= ix && mx <= ix + iw && my >= iy && my <= iy + pad_h;
                if (pad_hov && lmb_press) cloth_wind_pad_dragging_ = true;
                if (!lmb_down) cloth_wind_pad_dragging_ = false;
                if (cloth_wind_pad_dragging_) {
                    const f32 cx = ix + iw * 0.5f;
                    const f32 cy = iy + pad_h * 0.5f;
                    const f32 dx = (mx - cx) / std::max(iw * 0.42f, 1.0f);
                    const f32 dy = (my - cy) / std::max(pad_h * 0.42f, 1.0f);
                    const f32 mag = std::clamp(std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
                    cloth_wind_yaw_deg_ = std::atan2(dy, dx) * (180.0f / 3.14159265f);
                    if (cloth_wind_yaw_deg_ < 0.0f) cloth_wind_yaw_deg_ += 360.0f;
                    cloth_cfg.wind_strength = mag * 6.0f;
                    cloth_sync_scene_wind_ = false;
                    wind_dirty = true;
                }

                ui.rect_rounded(ix, iy, iw, pad_h, 6.0f * sc, theme.well,
                                cloth_wind_pad_dragging_ ? col_accent : col_border, 1.2f * sc);
                const f32 pcx = ix + iw * 0.5f;
                const f32 pcy = iy + pad_h * 0.5f;
                ui.line(ix + 6 * sc, pcy, ix + iw - 6 * sc, pcy, 1.0f, {1, 1, 1, 0.06f});
                ui.line(pcx, iy + 6 * sc, pcx, iy + pad_h - 6 * sc, 1.0f, {1, 1, 1, 0.06f});

                const f32 wyaw = math::radians(cloth_wind_yaw_deg_);
                const f32 wdx = std::cos(wyaw);
                const f32 wdy = std::sin(wyaw);
                const f32 wnorm = std::clamp(cloth_cfg.wind_strength / 6.0f, 0.0f, 1.0f);
                for (int gy = 0; gy < 4; ++gy) {
                    for (int gx = 0; gx < 6; ++gx) {
                        const f32 fx = ix + (static_cast<f32>(gx) + 0.5f) * (iw / 6.0f);
                        const f32 fy = iy + (static_cast<f32>(gy) + 0.5f) * (pad_h / 4.0f);
                        const f32 wave = std::sin(cloth_ui_time_ * 4.2f + static_cast<f32>(gx) * 0.7f + static_cast<f32>(gy) * 0.9f)
                                         * 0.25f * cloth_cfg.wind_turbulence;
                        const f32 alen = (5.0f + 10.0f * wnorm) * sc;
                        const f32 ang = wyaw + wave;
                        const f32 ax = std::cos(ang) * alen;
                        const f32 ay = std::sin(ang) * alen;
                        ui.line(fx - ax * 0.5f, fy - ay * 0.5f, fx + ax * 0.5f, fy + ay * 0.5f,
                                1.2f * sc, {0.33f, 0.78f, 1.00f, 0.22f + 0.35f * wnorm});
                    }
                }
                const f32 vec_rx = wdx * wnorm * (iw * 0.40f);
                const f32 vec_ry = wdy * wnorm * (pad_h * 0.40f);
                const f32 tip_x = pcx + vec_rx;
                const f32 tip_y = pcy + vec_ry;
                ui.line(pcx, pcy, tip_x, tip_y, 2.4f * sc, col_accent);
                ui.rect_rounded(pcx - 3 * sc, pcy - 3 * sc, 6 * sc, 6 * sc, 3 * sc, col_muted, {0,0,0,0}, 0);
                ui.rect_rounded(tip_x - 5 * sc, tip_y - 5 * sc, 10 * sc, 10 * sc, 5 * sc,
                                {0.38f, 0.88f, 1.00f, 1.0f}, {0.06f, 0.08f, 0.12f, 1.0f}, 1.2f * sc);
                ui.text(ix + 7 * sc, iy + 5 * sc,
                        std::format("{:.0f} deg  |  {:.2f} m/s", cloth_wind_yaw_deg_, cloth_cfg.wind_strength),
                        theme.font_caption * sc, {0.82f, 0.92f, 1.00f, 0.90f});
                iy += pad_h + 8 * sc;

                // 6. Wind Sliders (Unlocked Hurricane Range — Live)
                if (slider(6301, ix, iy, iw, sh_row, "Wind Force",  cloth_cfg.wind_strength,   0.0f, 25.0f, col_accent, "%.2f")) { cloth_sync_scene_wind_ = false; wind_dirty = true; }
                iy += sh_row + 5 * sc;
                if (slider(6313, ix, iy, iw, sh_row, "Turbulence",  cloth_cfg.wind_turbulence, 0.0f, 5.0f,  {0.35f, 0.86f, 0.88f, 1}, "%.2f")) wind_dirty = true;
                iy += sh_row + 5 * sc;
                if (slider(6314, ix, iy, iw, sh_row, "Wind Angle",  cloth_wind_yaw_deg_,       0.0f, 360.0f,col_amber,  "%.0f deg")) { cloth_sync_scene_wind_ = false; wind_dirty = true; }
                iy += sh_row + 5 * sc;
                if (slider(6315, ix, iy, iw, sh_row, "Wind Lift",   cloth_wind_pitch_deg_,   -45.0f, 45.0f, col_green,  "%.0f deg")) { cloth_sync_scene_wind_ = false; wind_dirty = true; }
                iy += sh_row + 8 * sc;

                // 7. Toggle Chips
                const f32 c2_w = (iw - 6.0f * sc) * 0.5f;
                if (btn(ix,              iy, c2_w, 24 * sc, cloth_scene_collisions_ ? "Collisions: ON" : "Collisions: OFF",
                        cloth_scene_collisions_, col_green, theme.font_caption)) {
                    cloth_scene_collisions_ = !cloth_scene_collisions_;
                }
                if (btn(ix + c2_w + 6*sc,iy, c2_w, 24 * sc, cloth_show_pins_ ? "Pin Handles: ON" : "Pin Handles: OFF",
                        cloth_show_pins_, col_accent, theme.font_caption)) {
                    cloth_show_pins_ = !cloth_show_pins_;
                }
                iy += 28 * sc;
                if (btn(ix,              iy, iw, 24 * sc, cloth_sync_scene_wind_ ? "Sync Scene Wind: ON" : "Sync Scene Wind: OFF (Manual Compass)",
                        cloth_sync_scene_wind_, col_accent, theme.font_caption)) {
                    cloth_sync_scene_wind_ = !cloth_sync_scene_wind_;
                }
                iy += 30 * sc;

                // 7b. Real-Time Cloth Solver Quality: Anti-Jelly Strain Lock, Rayleigh Stretch Damping, Self-Collision, Tethers + Live Stats
                ui.text(ix, iy, "Real-Time Cloth Solver", theme.font_caption * sc, col_muted);
                iy += 16 * sc;
                if (btn(ix,              iy, c2_w, 24 * sc, cloth_cfg.self_collision ? "Self Collision: ON" : "Self Collision: OFF",
                        cloth_cfg.self_collision, col_green, theme.font_caption)) {
                    cloth_cfg.self_collision = !cloth_cfg.self_collision;
                    cloth_sim_.set_self_collision(cloth_cfg.self_collision);
                }
                if (btn(ix + c2_w + 6*sc,iy, c2_w, 24 * sc, cloth_cfg.strain_limiting ? "Edge Strain Lock: ON" : "Edge Strain Lock: OFF",
                        cloth_cfg.strain_limiting, col_accent, theme.font_caption)) {
                    cloth_cfg.strain_limiting = !cloth_cfg.strain_limiting;
                    cloth_sim_.set_strain_limiting(cloth_cfg.strain_limiting, cloth_cfg.max_edge_strain, cloth_cfg.stretch_damping);
                }
                iy += 28 * sc;
                if (btn(ix,              iy, c2_w, 24 * sc, cloth_cfg.tethers ? "Pin Tethers: ON" : "Pin Tethers: OFF",
                        cloth_cfg.tethers, col_accent, theme.font_caption)) {
                    cloth_cfg.tethers = !cloth_cfg.tethers;
                    cloth_sim_.set_tethers(cloth_cfg.tethers, cloth_cfg.tether_slack);
                }
                const bool is_c4d_ultra = cloth_cfg.solver_iterations >= 20u;
                if (btn(ix + c2_w + 6*sc,iy, c2_w, 24 * sc, is_c4d_ultra ? "Solver: Ultra" : "Solver: Standard",
                        is_c4d_ultra, col_amber, theme.font_caption)) {
                    cloth_cfg.solver_iterations = is_c4d_ultra ? 12u : 22u;
                    cloth_sim_.set_solver_iterations(cloth_cfg.solver_iterations);
                }
                iy += 30 * sc;
                if (btn(ix, iy, iw, 24 * sc, cloth_gpu_enabled_ ? "Simulate on GPU: ON (beta)" : "Simulate on GPU: OFF",
                        cloth_gpu_enabled_, col_green, theme.font_caption)) {
                    cloth_gpu_enabled_ = !cloth_gpu_enabled_;
                    if (!cloth_gpu_enabled_) { world.cloth_gpu_unbind(); cloth_gpu_guid_ = 0; }
                    else cloth_gpu_rebind_ = true;
                    toast(cloth_gpu_enabled_ ? "GPU cloth ON (beta: no self collision / dihedral bending yet)" : "GPU cloth OFF - CPU solver");
                }
                iy += 30 * sc;
                if (slider(6318, ix, iy, iw, sh_row, "Friction",     cloth_cfg.friction,        0.0f, 1.0f,  col_amber,  "%.2f")) {
                    cloth_sim_.set_friction(cloth_cfg.friction);
                }
                iy += sh_row + 5 * sc;
                if (slider(6320, ix, iy, iw, sh_row, "Edge Strain",  cloth_cfg.max_edge_strain, 0.005f, 0.25f, col_green, "%.3f")) {
                    cloth_sim_.set_strain_limiting(cloth_cfg.strain_limiting, cloth_cfg.max_edge_strain, cloth_cfg.stretch_damping);
                }
                iy += sh_row + 5 * sc;
                if (slider(6321, ix, iy, iw, sh_row, "Stretch Damp", cloth_cfg.stretch_damping, 0.0f, 1.0f,  {0.38f, 0.84f, 1.0f, 1}, "%.2f")) {
                    cloth_sim_.set_strain_limiting(cloth_cfg.strain_limiting, cloth_cfg.max_edge_strain, cloth_cfg.stretch_damping);
                }
                iy += sh_row + 5 * sc;
                if (slider(6319, ix, iy, iw, sh_row, "Tether Slack", cloth_cfg.tether_slack,    0.0f, 0.20f, col_muted,  "%.2f")) {
                    cloth_sim_.set_tethers(cloth_cfg.tethers, cloth_cfg.tether_slack);
                }
                iy += sh_row + 6 * sc;
                {
                    const auto& cst = cloth_sim_.stats();
                    const bool stretch_ok = cst.max_stretch < 0.08f;
                    ui.rect_rounded(ix, iy, iw, 40 * sc, 6 * sc, col_card, col_border, 1.0f);
                    ui.text(ix + 10 * sc, iy + 5 * sc,
                            std::format("Stretch max {:.1f}%  avg {:.1f}%  |  {} x {} steps",
                                        cst.max_stretch * 100.0f, cst.mean_stretch * 100.0f, cst.substeps, cst.iterations),
                            theme.font_caption * sc, stretch_ok ? col_green : col_amber);
                    ui.text(ix + 10 * sc, iy + 21 * sc,
                            std::format("Contacts {}  self {}  |  {} cloth  {:.2f} ms CPU",
                                        cst.collider_contacts, cst.self_contacts, cloth_live_count_, cloth_step_ms_),
                            theme.font_caption * sc, col_muted);
                    iy += 46 * sc;
                }

                // 8. Action Buttons (Live Gust Impulse + Reset Cloth)
                if (btn(ix,              iy, c2_w, 28 * sc, "Wind Gust!", false, col_accent, theme.font_label)) {
                    const Vec3 gust_dir = math::length(cloth_cfg.wind) > 1e-3f ? math::normalize(cloth_cfg.wind) : Vec3{1.0f, 0.35f, 0.4f};
                    const Vec3 gust_w = gust_dir * 4.8f + Vec3{0.0f, 2.0f, 0.0f};
                    const Mat4 rot_m = ent.rotation_matrix();
                    const Vec3 gust_local{
                        rot_m.m[0][0] * gust_w.x + rot_m.m[0][1] * gust_w.y + rot_m.m[0][2] * gust_w.z,
                        rot_m.m[1][0] * gust_w.x + rot_m.m[1][1] * gust_w.y + rot_m.m[1][2] * gust_w.z,
                        rot_m.m[2][0] * gust_w.x + rot_m.m[2][1] * gust_w.y + rot_m.m[2][2] * gust_w.z,
                    };
                    cloth_sim_.apply_gust_impulse(gust_local);
                    cloth_gpu_gust_vel_ = gust_local;
                    cloth_gpu_gust_timer_ = 0.25f;
                    play_spatial_ping(ent.position, 0.85f);
                }
                if (btn(ix + c2_w + 6*sc,iy, c2_w, 28 * sc, "Reset Cloth", false, col_amber, theme.font_label)) {
                    rebuild_c = true;
                }
                iy += 34.0f * sc; // the last row must count toward the scroll height or it hides under the Details box

                if (rebuild_c) {
                    rebuild_cloth_mesh(world, ent);
                } else {
                    if (phys_dirty) {
                        cloth_sim_.set_physics_params(cloth_cfg.mass, cloth_cfg.stiffness, cloth_cfg.bending,
                                                      cloth_cfg.damping, cloth_cfg.gravity);
                    }
                    if (slack_dirty) {
                        cloth_sim_.set_pin_slack(cloth_cfg.pin_slack);
                    }
                    if (wind_dirty) {
                        sync_cloth_wind_from_angles();
                    }
                }
            } else if (ent.kind == EntityKind::DestructibleWall) {
                // ---- WP5 UNIFIED FRACTURE PIPELINE INSPECTOR (Replaces legacy LayeredDestructibleWall) ----
                const auto fst = fracture_sys_.stats();
                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "Fracture", theme.font_body * sc, col_amber);
                iy += 22 * sc;
                ui.rect_rounded(ix, iy, iw, 46 * sc, 6 * sc, col_card, col_border, 1.0f);
                ui.text(ix + 10 * sc, iy + 5 * sc,
                        std::format("Instances: {}  |  Clusters: {}  |  Bonds: {} intact",
                                    fst.instances, fst.clusters, fst.intact_bonds),
                        theme.font_label * sc, fst.intact_bonds > 0 ? col_green : col_amber);
                ui.text(ix + 10 * sc, iy + 24 * sc,
                        std::format("Broken: {}  |  Update: {:.2f} ms",
                                    fst.broken_bonds, fst.last_update_ms),
                        theme.font_label * sc, col_muted);
                iy += 54 * sc;

                if (cta(ix, iy, iw, 32 * sc, "Open Fracture Studio", col_amber, theme.font_label)) {
                    open_fracture_studio(false);
                }
                iy += 38 * sc;
                if (cta(ix, iy, iw, 30 * sc, "Detonate Structural Blast", col_danger, theme.font_label)) {
                    shatter_destructible_wall(world, ent, {0.0f, 1.1f, 0.0f});
                }
                iy += 36 * sc;
                ui.text(ix, iy, "3D Spatial Audio Stereo Meter (L / R)", theme.font_label * sc, col_muted);
                iy += 20 * sc;
                slider(6406, ix, iy, iw, sh_row, "3D Audio Gain", audio_gain, 0.1f, 2.0f, col_green, "%.2fx");
                iy += sh_row + 7 * sc;
                ui.rect_rounded(ix, iy, iw, 14 * sc, 4 * sc, col_card, col_border, 1.0f);
                ui.rect_rounded(ix + 2 * sc, iy + 2 * sc, std::max(6 * sc, (iw - 4 * sc) * audio_meter_l), 10 * sc, 3 * sc, col_green);
                ui.text(ix + 6 * sc, iy + 1 * sc, "Left Channel", theme.font_caption * sc, col_text);
                iy += 18 * sc;
                ui.rect_rounded(ix, iy, iw, 14 * sc, 4 * sc, col_card, col_border, 1.0f);
                ui.rect_rounded(ix + 2 * sc, iy + 2 * sc, std::max(6 * sc, (iw - 4 * sc) * audio_meter_r), 10 * sc, 3 * sc, col_accent);
                ui.text(ix + 6 * sc, iy + 1 * sc, "Right Channel", theme.font_caption * sc, col_text);
            } else if (ent.kind == EntityKind::GridBox) {
                // ---- NOVA ENGINE NATIVE GRID MATERIAL BOX INSPECTOR ----
                const Vec4 nova_orange = theme.domain_physics;
                ui.rect(ix, iy, iw, 1.2f * sc, col_border);
                iy += 10 * sc;
                ui.text(ix, iy, "Grid Material Box", theme.font_body * sc, nova_orange);
                iy += 22 * sc;
                ui.rect_rounded(ix, iy, iw, 44 * sc, 6 * sc, col_card, col_border, 1.0f);
                ui.text(ix + 10 * sc, iy + 5 * sc,
                        std::format("Size: {:.2f} x {:.2f} x {:.2f} m  |  Grid: {}x{}",
                                    ent.grid_box_cfg->size.x, ent.grid_box_cfg->size.y, ent.grid_box_cfg->size.z,
                                    ent.grid_box_cfg->grid_density, ent.grid_box_cfg->grid_density),
                        theme.font_label * sc, col_text);
                ui.text(ix + 10 * sc, iy + 23 * sc,
                        std::format("Variant: {}  |  Dmg {:.0f}%  |  Wear {:.0f}%",
                                    renderer::grid_box_variant_name(ent.grid_box_cfg->variant),
                                    ent.grid_box_cfg->damage * 100.0f, ent.grid_box_cfg->wear * 100.0f),
                        theme.font_label * sc, nova_orange);
                iy += 52 * sc;

                // Quick 5x2 variant switcher right inside Inspector!
                const f32 qvw = (iw - 16 * sc) / 5.0f;
                const f32 qvh = 22 * sc;
                for (int vi = 0; vi < 10; ++vi) {
                    const int vc = vi % 5;
                    const int vr = vi / 5;
                    const auto vv = static_cast<renderer::GridBoxVariant>(vi);
                    const f32 vx = ix + static_cast<f32>(vc) * (qvw + 4 * sc);
                    const f32 vy = iy + static_cast<f32>(vr) * (qvh + 4 * sc);
                    const bool act_v = (ent.grid_box_cfg->variant == vv);
                    if (uictx.button_at(vx, vy, qvw, qvh, renderer::grid_box_variant_name(vv), act_v, nova_orange, theme.font_label)) {
                        ent.grid_box_cfg->variant = vv;
                        grid_box_studio_.cfg = *ent.grid_box_cfg;
                        grid_box_studio_.dirty_maps = true;
                        apply_grid_box_to_selected(world, *ent.grid_box_cfg);
                    }
                }
                iy += (qvh + 4 * sc) * 2.0f + 6 * sc;

                if (cta(ix, iy, iw, 32 * sc, "Open Grid Material Box Studio", nova_orange, theme.font_label)) {
                    open_grid_box_studio(false);
                }
                iy += 38 * sc;
                if (cta(ix, iy, iw, 28 * sc, "+ Spawn All 10 Variants Lineup", col_accent, theme.font_label)) {
                    const Vec3 fwd_g = math::normalize(cam.target - cam.position);
                    const Vec3 rgt_g = math::normalize(math::cross(fwd_g, {0.0f, 1.0f, 0.0f}));
                    Vec3 p = ent.position + rgt_g * 2.4f;
                    p.y = ground_height_at(p.x, p.z);
                    spawn_grid_box_variant_lineup(world, p, rgt_g, fwd_g);
                }
