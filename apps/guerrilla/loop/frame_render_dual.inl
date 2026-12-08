        // ---- shadow map follows the player / editor focus, snapped to shadow texels to maximize PRISM-VSM cache hits!
        const bool large_imported_world = studio.blank_scene && !studio.clay_scene && studio.recommended_z_far() > 250.0f;
        f32 target_shadow_radius = studio.clay_scene ? 20.0f : (large_imported_world ? 56.0f : (studio.blank_scene ? 14.0f : 40.0f));
        if (studio.blank_scene && !studio.clay_scene && !large_imported_world &&
            studio.selected >= 0 && studio.selected < static_cast<int>(studio.entities.size())) {
            const auto& se = studio.entities[static_cast<usize>(studio.selected)];
            if (se.kind == craft::EntityKind::Mesh) {
                target_shadow_radius = 8.0f; // 3.9 mm ultra-crisp studio shadow texels around inspected .glb / props!
            }
        }
        settings.shadow_radius = target_shadow_radius;
        settings.bounce = studio.clay_scene ? 0.92f : std::max(quality->bounce, 0.64f);
        settings.ssao = studio.clay_scene ? 0.95f : quality->ssao;
        settings.ssao_radius = studio.clay_scene ? 0.82f : 0.70f;
        // Disable coarse 1024-texel top-down height-map contact_ao on ultra-smooth Clay GI road (GTAO + 36-tap Bilinear PCSS are cleaner!)
        settings.contact_ao = studio.clay_scene ? 0.0f : 0.70f;
        settings.rt_indirect = (studio.clay_scene ? 0.85f : 1.0f) * studio.render_controls.rt_indirect;
        // 4-quadrant stratified half-res GI rays per frame -> ultra-smooth cinema GI even during fast camera motion!
        settings.rt_gi_rays = std::clamp(studio.render_controls.rt_gi_rays, 1u, 4u);
        settings.rt_gi_distance = studio.render_controls.rt_gi_distance;
        settings.rt_ao_radius = studio.render_controls.rt_ao_radius;
        settings.rt_reflections = studio.render_controls.rt_reflections;
        // Art direction: the golden-hour sun sits in the mountain pass, so only the village itself
        // shadows it (the far peaks would otherwise eclipse it at this elevation).
        settings.rt_shadow_distance = (studio.clay_scene || studio.blank_scene)
                                          ? std::clamp(studio.recommended_z_far() * 0.35f, 150.0f, 220.0f)
                                          : 120.0f;
        settings.ray_tracing = !no_rt && studio.render_controls.ray_tracing;
        settings.path_tracing = !no_rt && studio.render_controls.path_tracing;
        settings.pt_denoise = studio.render_controls.pt_denoise;
        settings.pt_restore = studio.render_controls.pt_restore;
        settings.pt_max_bounces = studio.render_controls.pt_max_bounces;
        settings.pt_samples_per_frame = studio.render_controls.pt_samples_per_frame;
        settings.pt_firefly_clamp = studio.render_controls.pt_firefly_clamp;
        settings.pt_motion_bounces = studio.render_controls.pt_motion_bounces;
        settings.anti_aliasing = studio.render_controls.anti_aliasing;
        settings.upscaler = studio.render_controls.upscaler;
        settings.upscale_quality = studio.render_controls.upscale_quality;
        settings.taa = !no_taa;
        settings.lod_pixel_error = studio.render_controls.lod_pixel_error;
        world.set_texture_max_size(studio.texture_cap_for(device->vram_stats().total_bytes));
        studio.sync_texture_streaming(world);
        // Editor VSync toggle (the exported game keeps its manifest setting; --no-vsync always wins).
        if (!standalone_game_mode && !cli_novsync_set && device->vsync() != studio.render_controls.vsync) {
            device->set_vsync(studio.render_controls.vsync);
        }
        settings.frustum_culling = studio.render_controls.frustum_culling;
        settings.rt_debug_view = rt_view != 0u ? rt_view : studio.render_controls.rt_debug_view;
        {
            const Vec3 sun_raw = math::normalize(settings.sun_direction);
            // Keep shadow-map camera safely above horizon during sub-horizon Hillaire twilight
            const Vec3 sun = math::normalize(Vec3{sun_raw.x, std::max(sun_raw.y, 0.05f), sun_raw.z});
            const Vec3 lf = -sun;
            const Vec3 lr = math::normalize(math::cross(lf, {0, 1, 0}));
            const Vec3 lu = math::cross(lr, lf);
            Vec3 focus{0.0f, 0.0f, -10.0f};
            if (studio.editor_mode) {
                if (studio.clay_scene) {
                    focus = {0.0f, 0.0f, -2.0f}; // Covers entire clay courtyard from foreground blocks to distant canopy!
                } else if (studio.blank_scene) {
                    // Tight studio focus around selected object (if movable) or central studio platform for razor-sharp 6mm shadows!
                    if (studio.selected >= 0 && studio.selected < static_cast<int>(studio.entities.size()) &&
                        studio.entities[static_cast<usize>(studio.selected)].kind != craft::EntityKind::Terrain) {
                        const Vec3 wc = studio.entities[static_cast<usize>(studio.selected)].world_center();
                        focus = {std::round(wc.x * 0.5f) * 2.0f, std::round(wc.y * 0.5f) * 2.0f, std::round(wc.z * 0.5f) * 2.0f};
                    } else {
                        focus = {std::round(editor_cam_pos.x * 0.5f) * 2.0f, 0.0f, std::round((editor_cam_pos.z - 6.0f) * 0.5f) * 2.0f};
                    }
                } else {
                    focus = {std::round(editor_cam_pos.x * 0.25f) * 4.0f, 0.0f, std::round((editor_cam_pos.z - 12.0f) * 0.25f) * 4.0f};
                }
            } else {
                focus = feet + Vec3{std::cos(yaw), 0.0f, std::sin(yaw)} * (settings.shadow_radius * 0.45f);
            }
            const f32 texel = 2.0f * settings.shadow_radius / static_cast<f32>(quality->shadow_map);
            const f32 cr = math::dot(focus, lr), cu = math::dot(focus, lu);
            settings.shadow_center = focus + lr * (std::round(cr / texel) * texel - cr) +
                                     lu * (std::round(cu / texel) * texel - cu);
        }

        prof::pop(); // input_gameplay
        studio.tick_animation(dt, world);
        studio.tick_audio(frame_dt); // Phase I.1: music crossfades (real time, also under the pause menu) + mixer save

        // ---- assemble the frame (Clay GI Benchmark OR New Scene custom world OR Village + editable NOVA Craft entities)
        prof::push("build_items");
        items.clear();
        const bool isolate_edit = studio.editor_mode && studio.mesh_edit.active && studio.mesh_edit.isolate_view &&
                                  studio.selected >= 0 && studio.selected < static_cast<int>(studio.entities.size());
        if (!isolate_edit) {
            if (studio.clay_scene) {
                studio.push_clay_layers(items);
            } else if (!studio.blank_scene) {
                items.assign(level.begin(), level.end());
            }
        }
        const u32 sel_gid = (studio.selected >= 0 && studio.selected < static_cast<int>(studio.entities.size()))
                                ? studio.entities[static_cast<usize>(studio.selected)].group_id
                                : 0u;
        studio.tick_chrono_glide(dt, world);
        const bool show_selection = studio.editor_mode && studio.ui_visible && !studio.project_hub &&
                                    studio.show_selection_box &&
                                    !studio.inspect_sky && !studio.inspect_camera && !studio.mesh_edit.active &&
                                    !studio.pose_editor_active(); // Pose Mode: no entity outline / cage
        const int play_pawn_idx = !studio.editor_mode ? studio.find_active_player_pawn() : -1;
        bool drew_play_pawn_char = false;
        const rhi::Extent stream_bb = device->back_buffer_extent();
        const f32 stream_vp_w = studio.main_viewport_rect.z > 64.0f ? studio.main_viewport_rect.z : std::max(1.0f, static_cast<f32>(stream_bb.width));
        const f32 stream_vp_h = studio.main_viewport_rect.w > 64.0f ? studio.main_viewport_rect.w : std::max(1.0f, static_cast<f32>(stream_bb.height));
        studio.evaluate_world_streaming(camera, stream_vp_w, stream_vp_h, gpu_stats.summarize().avg_ms, dt);
        // Streaming hints (render item 7): meshes hidden by culling or in an approaching cell stay resident.
        static std::vector<WorldDrawItem> stream_hints;
        stream_hints.clear();
        for (usize ei = 0; ei < studio.entities.size(); ++ei) {
            if (isolate_edit && static_cast<int>(ei) != studio.selected) continue;
            const craft::CraftEntity& e = studio.entities[ei];
            if (!e.visible) continue;
            if (!studio.is_entity_streamed_visible(ei)) {
                if (studio.is_entity_stream_resident(ei) && e.kind == craft::EntityKind::Mesh) {
                    auto hi = studio.to_visual_draw_item(e);
                    for (usize k = 1; k < e.poly_slot_meshes.size(); ++k) {
                        if (e.poly_slot_meshes[k].id == 0u) continue;
                        auto hk = hi;
                        hk.mesh = e.poly_slot_meshes[k];
                        hk.vgeo = {};
                        stream_hints.push_back(hk);
                    }
                    stream_hints.push_back(hi);
                }
                continue;
            }
            // Hide CineCamera, PointLight, TriggerZone & EnemyGuard editor proxies in Play Mode (or Clean Cinema View)!
            if (e.kind == craft::EntityKind::RigidEmitter || e.kind == craft::EntityKind::Disintegrator) {
                continue; // Drawn via crisp 3D wireframe + instanced Mega-Batch draws!
            }
            if (e.kind == craft::EntityKind::PointLight && (!studio.editor_mode || !studio.ui_visible)) {
                continue;
            }
            if (e.smart->enabled && !studio.editor_mode &&
                (e.smart->role == craft::SmartActorRole::TriggerZone || e.smart->role == craft::SmartActorRole::EnemyGuard)) {
                continue;
            }
            if (e.kind == craft::EntityKind::CineCamera &&
                (!studio.editor_mode || static_cast<int>(ei) == studio.piloted_camera_entity)) {
                continue;
            }
            if (e.kind == craft::EntityKind::PlayerPawn) {
                if (!studio.editor_mode) {
                    if (static_cast<int>(ei) == play_pawn_idx && studio.pawn_system().state.camera.render_character_body) {
                        if (studio.has_pawn_character_gpu()) {
                            studio.push_pawn_character_draws(items, feet, studio.pawn_system().state.body_yaw, 1.0f, false);
                            drew_play_pawn_char = true;
                        } else {
                            auto di = e.to_draw_item();
                            const f32 byaw = studio.pawn_system().state.body_yaw;
                            const f32 p_yaw = std::atan2(-std::cos(byaw), -std::sin(byaw));
                            di.transform = math::translate(feet) * math::rotate({0, 1, 0}, p_yaw) * math::scale(e.scale);
                            items.push_back(std::move(di));
                            drew_play_pawn_char = true;
                        }
                    }
                    continue;
                }
                if (studio.has_pawn_character_gpu()) {
                    const Vec3 pf = e.forward_dir();
                    const f32 eyaw = std::atan2(pf.z, pf.x);
                    const bool sel = show_selection && (static_cast<int>(ei) == studio.selected);
                    const usize prev_n = items.size();
                    studio.push_pawn_character_draws(items, e.position, eyaw, 1.0f, sel);
                    if (studio.is_entity_live_dissolving(e)) {
                        for (usize pi = prev_n; pi < items.size(); ++pi) items[pi].dissolve_clip = true;
                    }
                    drew_play_pawn_char = true;
                    continue;
                }
            }
            auto di = studio.to_visual_draw_item(e);
            if (show_selection && (static_cast<int>(ei) == studio.selected || (sel_gid != 0u && e.group_id == sel_gid))) {
                di.selected = true;
            }
            if (studio.is_entity_live_dissolving(e)) {
                di.dissolve_clip = true;
            }
            // Edited multi-material meshes: one extra draw per material slot (slot 0 is `di` itself)
            for (usize k = 1; k < e.poly_slot_meshes.size(); ++k) {
                if (e.poly_slot_meshes[k].id == 0u) continue;
                auto dk = di;
                dk.mesh = e.poly_slot_meshes[k];
                dk.vgeo = {};
                if (k < e.poly_slot_materials.size()) dk.material = e.poly_slot_materials[k];
                items.push_back(std::move(dk));
            }
            items.push_back(std::move(di));
        }
        // Always draw the NOVA_MAN character mesh in Play Mode OR Editor Simulate even if no PlayerPawn entity exists!
        if (!drew_play_pawn_char && studio.has_pawn_character_gpu() &&
            ((!studio.editor_mode && studio.pawn_system().state.camera.render_character_body) ||
             (studio.editor_mode && studio.is_pawn_ragdoll_active()))) {
            studio.push_pawn_character_draws(items, feet, studio.pawn_system().state.body_yaw, 1.0f, false);
        }
        if (!studio.editor_mode) studio.ai_push_draws(items);
        studio.push_mega_light_fixtures(items);
        studio.push_houdini_debris_draw(items);
        studio.push_rigid_emitter_draws(items);
        studio.push_disintegrator_draws(items);
        if (!studio.blank_scene) {
            for (const Target& t : targets) {
                const Mat4 f = target_frame(t);
                WorldDrawItem plate{plate_id, f};
                plate.material = steel_mat;
                plate.two_sided = true;
                items.push_back(plate);
                WorldDrawItem base{base_id, math::translate(t.base) * math::rotate({0, 1, 0}, t.yaw)};
                base.material = post_mat;
                items.push_back(base);
            }
        }
        for (const Particle& q : particles) {
            const f32 fade = q.spark ? 1.0f - q.life / q.max_life : 1.0f;
            WorldDrawItem chip{chip_id, math::translate(q.position) * math::rotate(q.spin_axis, q.spin) *
                                            math::scale(Vec3{q.size, q.size, q.size * (q.spark ? 4.0f : 1.0f)} *
                                                        std::max(fade, 0.2f))};
            chip.material = q.spark ? spark_mat : dust_mat;
            chip.casts_shadow = !q.spark;
            items.push_back(chip);
        }

        // Viewmodel: built in weapon space, then shrunk about the eye (keeps its screen size but
        // stops the barrel poking through walls) and attached to the camera.
        constexpr f32 kVmScale = 0.4f;
        const Vec3 look_delta{input.mouse_dx(), input.mouse_dy(), 0};
        sway = approach(sway, Vec3{-look_delta.x * 0.0009f, look_delta.y * 0.0009f, 0}, 8.0f, dt);
        const Vec3 hip_offset{0.19f, -0.225f, -0.30f};
        const Vec3 sight_mid = (vm.rear_sight + vm.front_sight) * 0.5f;
        // Eye a few mm above the sight line, ~0.37 m behind the rear sight (cheek on the stock).
        const Vec3 ads_offset{-sight_mid.x, -vm.rear_sight.y - 0.006f, -0.37f - vm.rear_sight.z};
        Vec3 offset = math::lerp(hip_offset, ads_offset, smooth01(ads));
        const f32 sprint_w = sprint && move_speed > 1.0f ? 1.0f : 0.0f;
        sprint_blend = approach(sprint_blend, sprint_w, 8.0f, dt);
        const f32 weapon_bob = (1.0f - 0.85f * ads) * bob_amount;
        offset += Vec3{std::sin(bob_phase) * 0.011f * weapon_bob, -std::abs(std::cos(bob_phase)) * 0.009f * weapon_bob,
                       kick * 0.022f};
        // Reload: tilt the rifle, drop the magazine, seat a new one.
        f32 reload_tilt = 0.0f, mag_drop = 0.0f;
        if (reload_timer >= 0.0f) {
            const f32 r = reload_timer / reload_duration;
            reload_tilt = smooth01(r / 0.15f) * (1.0f - smooth01((r - 0.85f) / 0.15f));
            mag_drop = r < 0.5f ? smooth01((r - 0.15f) / 0.2f) : 1.0f - smooth01((r - 0.55f) / 0.25f);
        }
        const Mat4 cam_world = basis(right, up, -forward, eye);
        const Mat4 gun = cam_world * math::scale({kVmScale, kVmScale, kVmScale}) * math::translate(offset) *
                         math::rotate({0, 1, 0}, sway.x + 0.03f * sprint_blend) *
                         math::rotate({1, 0, 0}, sway.y + kick * 0.035f - 0.45f * sprint_blend - 0.18f * reload_tilt) *
                         math::rotate({0, 0, 1}, 0.55f * reload_tilt + 0.25f * sprint_blend);
        const Mat4 mag = gun * math::translate(vm.magazine_pivot + Vec3{0, -0.32f * mag_drop, 0.06f * mag_drop}) *
                         math::rotate({1, 0, 0}, 0.5f * mag_drop) * math::translate(-vm.magazine_pivot);
        const f32 left_follow = smooth01(mag_drop * 1.6f);
        const Mat4 left = gun * math::translate(Vec3{0.0f, -0.30f * left_follow, 0.28f * left_follow});
        auto push_parts = [&](const std::vector<VmPart>& parts, const Mat4& m) {
            for (const VmPart& p : parts) {
                WorldDrawItem it{p.mesh, m};
                it.material = p.material;
                it.two_sided = p.two_sided;
                it.casts_shadow = false; // too small for the shadow map; still receives shadows
                items.push_back(it);
            }
        };
        bool flash_on = !studio.editor_mode && !web_ui_active && flash_timer > 0.0f && !studio.pawn_system().has_melee_combat();
        if (!studio.editor_mode && !web_ui_active && !studio.pawn_system().has_melee_combat() &&
            studio.pawn_system().state.camera.render_fps_viewmodel) {
            if (rig) {
                rig->update({dt, move_speed, grounded, sprint, ads});
                constexpr f32 kRigScale = 0.4f;
                const Mat4 view_to_world = cam_world * math::scale({kRigScale, kRigScale, kRigScale}) *
                                           math::translate(Vec3{0.05f, -0.055f, 0.03f} * (1.0f - smooth01(ads)) +
                                                           Vec3{0.0f, 0.0f, kick * 0.02f * ads}) *
                                           math::rotate({0, 1, 0}, sway.x) * math::rotate({1, 0, 0}, sway.y);
                rig->push_items(items, view_to_world);
                if (flash_on) {
                    push_parts(vm_flash, view_to_world * rig->flash_to_view(ads, vm.muzzle) *
                                             math::translate(vm.muzzle) * math::rotate({0, 0, 1}, flash_roll) *
                                             math::scale({1.0f, 1.0f, rng.range(0.8f, 1.25f)}) *
                                             math::translate(-vm.muzzle));
                    // Place muzzle flash light slightly ahead of flash hider (-Z in view space) for natural warm bounce
                    // without blowing out the handguard & tactical sleeve into 200x chrome glare!
                    settings.point_light_position =
                        math::transform_point(view_to_world, rig->muzzle_view(ads) + Vec3{0.0f, 0.05f, -0.22f});
                }
            } else {
                push_parts(vm_weapon, gun);
                push_parts(vm_mag, mag);
                push_parts(vm_right, gun);
                push_parts(vm_left, left);
                if (flash_on) {
                    push_parts(vm_flash, gun * math::translate(vm.muzzle) * math::rotate({0, 0, 1}, flash_roll) *
                                             math::scale({1.0f, 1.0f, rng.range(0.8f, 1.25f)}) *
                                             math::translate(-vm.muzzle));
                    settings.point_light_position = math::transform_point(gun, vm.muzzle + Vec3{0.0f, 0.05f, -0.18f});
                }
            }
        }
        // TPS: flash + light at the pistol muzzle in the character's hands
        if (flash_on && !studio.pawn_system().state.camera.render_fps_viewmodel) {
            Mat4 muzzle_world;
            if (studio.pawn_weapon_muzzle_world(feet, studio.pawn_system().state.body_yaw, muzzle_world)) {
                // vm_flash points along -Z around vm.muzzle: flip it onto the pistol's +Z barrel, pistol-sized
                push_parts(vm_flash, muzzle_world * math::rotate({0, 1, 0}, math::kPi) * math::rotate({0, 0, 1}, flash_roll) *
                                         math::scale({0.55f, 0.55f, 0.55f * rng.range(0.8f, 1.25f)}) *
                                         math::translate(-vm.muzzle));
                settings.point_light_position = math::transform_point(muzzle_world, Vec3{0.0f, 0.02f, 0.10f});
            } else {
                flash_on = false;
            }
        }
        if (flash_on) {
            settings.point_light_color = Vec3{4.2f, 2.2f, 0.85f} * rng.range(0.85f, 1.15f);
        } else {
            settings.point_light_color = {0, 0, 0};
        }
        settings.crosshair_px = (!studio.editor_mode && !web_ui_active && ads < 0.4f && !headless) ? 7.0f + std::min(move_speed, 6.0f) * 1.5f : 0.0f;
        if (headless && !script_ads && !studio.editor_mode && !web_ui_active) {
            settings.crosshair_px = 7.0f;
        }

        prof::pop(); // build_items
        const platform::WindowSize size = window->size();
        if (!headless && (size.width == 0 || size.height == 0)) {
            continue; // minimized: skip rendering cleanly
        }
        if (!headless && (size.width != device->back_buffer_extent().width ||
                          size.height != device->back_buffer_extent().height)) {
            device->resize(size.width, size.height);
        }

        // Update NOVA Craft Panel UI, 3D Gizmos, Drag & Drop, Window Controls, and live Time-of-Day sun slider!
        const rhi::Extent bb = device->back_buffer_extent();
        craft::WindowAction win_act = craft::WindowAction::None;
        prof::push("editor_ui"); // popped right before the frame is rendered
        if (web_ui_active) {
            // Live HTML Game Menu takes over full-screen overlay cleanly (0 studio panel interference!)
            ui_overlay.begin(bb.width, bb.height);
            web_ui.update_and_draw(ui_overlay, input, web_ui_bindings, bb.width, bb.height, frame_dt);
        } else if (standalone_game_mode) {
            // Exported Standalone Game: zero Editor UI, clean Game HUD + built-in ESC Pause Menu!
            ui_overlay.begin(bb.width, bb.height);
            bool html_game_menu = false; // Phase H.2: the HUD's own "pause" / "victory" / "gameover" panel
            if (hud_ui.loaded()) {
                if (!hud_was_playing) hud_ui.reset_panels();
                hud_was_playing = true;
                html_game_menu = studio.sync_game_flow_html_panels(hud_ui);
                const bool show = !standalone_paused || html_game_menu;
                hud_ui.set_visible(show);
                if (show) {
                    hud_ui.region = math::Vec4{0.0f, 0.0f, 0.0f, 0.0f};
                    hud_ui.update_and_draw(ui_overlay, input, web_ui_bindings, bb.width, bb.height, frame_dt);
                }
            }
            if (!headless && !html_game_menu) {
                // Phase H.1: built-in Pause / Victory / Game Over menu (resume, checkpoint, save / load, restart, quit)
                const auto ga = studio.draw_game_flow_overlay(ui_overlay, input, math::Vec4{0.0f, 0.0f, 0.0f, 0.0f},
                                                              bb.width, bb.height, standalone_cfg.title);
                if (ga == craft::Studio::GameMenuAction::Quit) win_act = craft::WindowAction::Close;
                if (ga == craft::Studio::GameMenuAction::MainMenu && web_ui.loaded()) {
                    web_ui.reset_panels(); // the game stays paused behind its main menu
                    web_ui.set_visible(true);
                }
            }
            web_ui.update_and_draw(ui_overlay, input, web_ui_bindings, bb.width, bb.height, frame_dt);
        } else {
            // Live real hardware telemetry sampler (sampled every 0.4s — zero per-frame overhead!)
            {
                static f32 tel_accum = 1.0f;
                tel_accum += dt;
                if (tel_accum >= 0.40f) {
                    tel_accum = 0.0f;
                    const auto cs = cpu_stats.summarize();
                    const auto gs = gpu_stats.summarize();
                    studio.live_fps = static_cast<f32>(cs.avg_fps > 0.1 ? cs.avg_fps : (gs.avg_ms > 0.05 ? 1000.0 / gs.avg_ms : 0.0));
                    const f64 tel_frame_ms = std::max(cs.avg_ms, std::max(gs.avg_ms, 0.1));
                    studio.live_gpu_pct = static_cast<f32>(std::clamp((gs.avg_ms / tel_frame_ms) * 100.0, 0.0, 100.0));
                    const auto vr = device->vram_stats();
                    constexpr f32 kInvGb = 1.0f / (1024.0f * 1024.0f * 1024.0f);
                    studio.live_vram_used_gb = static_cast<f32>(vr.used_bytes) * kInvGb;
                    studio.live_vram_total_gb = static_cast<f32>(vr.total_bytes) * kInvGb;
#if defined(_WIN32)
                    PROCESS_MEMORY_COUNTERS_EX pmc{};
                    pmc.cb = sizeof(pmc);
                    if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                                                reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&pmc), sizeof(pmc))) {
                        studio.live_ram_used_gb = static_cast<f32>(pmc.WorkingSetSize) * kInvGb;
                    }
                    MEMORYSTATUSEX msx{};
                    msx.dwLength = sizeof(msx);
                    if (GlobalMemoryStatusEx(&msx)) {
                        studio.live_ram_total_gb = static_cast<f32>(msx.ullTotalPhys) * kInvGb;
                    }
                    static bool cpu_init = false;
                    static u64 prev_wall = 0, prev_proc = 0;
                    static u32 num_cores = 1;
                    FILETIME ft_cr{}, ft_ex{}, ft_kr{}, ft_us{}, ft_now{};
                    GetSystemTimeAsFileTime(&ft_now);
                    if (GetProcessTimes(GetCurrentProcess(), &ft_cr, &ft_ex, &ft_kr, &ft_us)) {
                        auto to_u64 = [](FILETIME ft) -> u64 {
                            return (static_cast<u64>(ft.dwHighDateTime) << 32) | static_cast<u64>(ft.dwLowDateTime);
                        };
                        const u64 now_w = to_u64(ft_now);
                        const u64 now_p = to_u64(ft_kr) + to_u64(ft_us);
                        if (!cpu_init) {
                            SYSTEM_INFO si{};
                            GetSystemInfo(&si);
                            num_cores = std::max<u32>(1u, static_cast<u32>(si.dwNumberOfProcessors));
                            cpu_init = true;
                        } else if (now_w > prev_wall) {
                            const f64 pct = (static_cast<f64>(now_p - prev_proc) /
                                             (static_cast<f64>(now_w - prev_wall) * static_cast<f64>(num_cores))) * 100.0;
                            studio.live_cpu_pct = static_cast<f32>(std::clamp(pct, 0.0, 100.0));
                        }
                        prev_wall = now_w;
                        prev_proc = now_p;
                    }
#endif
                }
            }
            studio.game_ui_studio_.canvas_visible = false;
            win_act = studio.update_and_draw(ui_overlay, world, input, camera, bb.width, bb.height, dt,
                                             gpu_stats.summarize().avg_ms, world.stats().shadow_cached, headless,
                                             window->is_fullscreen(), window->is_maximized());
            if (studio.consume_input_reset_request()) {
                input.reset();
            }
            // ---- NOVA Game UI Studio Bridge (Live Bake, Auto Hot-Reload, Notifications, 3D Markers & Editor Preview!) ----
            {
                auto& guis = studio.game_ui_studio_;
                auto& req = guis.req;
                if (req.bake_html && !req.path.empty()) {
                    req.bake_html = false;
                    renderer::WebUiRuntime& tgt = (req.target_slot == 0) ? hud_ui : web_ui;
                    const bool transp = (req.target_slot == 0);
                    if (tgt.bake_and_load_html(*device, req.path, webbake_script.string(), transp)) {
                        if (req.target_slot == 0) tgt.hud_mode = true;
                        studio.toast("Baked & Loaded -> " + tgt.status_message);
                    } else {
                        studio.toast("HTML Bake Failed: " + tgt.status_message);
                    }
                }
                if (req.clear_notifs) {
                    req.clear_notifs = false;
                    hud_ui.clear_notifications();
                    web_ui.clear_notifications();
                }
                if (req.push_notif) {
                    req.push_notif = false;
                    renderer::WebUiRuntime& tgt = (guis.target_slot == 0) ? hud_ui : web_ui;
                    tgt.push_notification(req.notif_title, req.notif_sub, req.notif_channel,
                                          req.notif_duration, req.notif_icon, req.notif_accent);
                }
                if (req.toggle_panel_req && !req.panel_name.empty()) {
                    req.toggle_panel_req = false;
                    renderer::WebUiRuntime& tgt = (guis.target_slot == 0) ? hud_ui : web_ui;
                    tgt.toggle_panel(req.panel_name);
                }
                if (req.clear_markers) {
                    req.clear_markers = false;
                    hud_ui.clear_world_markers();
                }

                // Step 1 Visual Layout Editor actions (save .nui.json, undo, add RadialBar/TextInput, property edits!)
                {
                    renderer::WebUiRuntime& etgt = (guis.target_slot == 0) ? hud_ui : web_ui;
                    if (req.save_layout) {
                        req.save_layout = false;
                        if (etgt.save_manifest()) {
                            etgt.mark_layout_dirty(false);
                            studio.toast("Saved UI Layout -> " + std::filesystem::path(etgt.manifest_path).filename().string());
                        } else {
                            studio.toast("Save Layout failed: no active .nui.json manifest loaded.");
                        }
                    }
                    if (req.undo_layout) {
                        req.undo_layout = false;
                        if (etgt.undo_layout_edit()) {
                            studio.toast(std::format("Undid UI layout edit ({} left)", etgt.layout_undo_count()));
                        } else {
                            studio.toast("Nothing to Undo");
                        }
                    }
                    if (req.redo_layout) {
                        req.redo_layout = false;
                        if (etgt.redo_layout_edit()) {
                            studio.toast(std::format("Redid UI layout edit ({} left)", etgt.layout_redo_count()));
                        } else {
                            studio.toast("Nothing to Redo");
                        }
                    }
                    if (req.select_widget_delta) {
                        req.select_widget_delta = false;
                        const int n = static_cast<int>(etgt.widget_count());
                        if (n > 0) {
                            int cur = etgt.edit_selected_idx();
                            cur = (cur < 0) ? 0 : (((cur + req.select_delta) % n + n) % n);
                            etgt.set_edit_selected_idx(cur);
                        }
                    }
                    if (req.delete_selected_widget) {
                        req.delete_selected_widget = false;
                        if (etgt.remove_widget(etgt.edit_selected_idx())) {
                            studio.toast("Removed widget from UI layout (Ctrl+Z to undo)");
                        }
                    }
                    if (req.add_radial_bar) {
                        req.add_radial_bar = false;
                        renderer::WebUiRuntime::Widget rw{};
                        rw.id = "radial_" + std::to_string(etgt.widget_count() + 1u);
                        rw.panel = "main";
                        rw.kind = renderer::WebUiRuntime::WidgetKind::RadialBar;
                        rw.x = 1740.0f;
                        rw.y = 880.0f;
                        rw.w = 110.0f;
                        rw.h = 110.0f;
                        rw.anchor_x = 1.0f;
                        rw.anchor_y = 1.0f;
                        rw.bind = "pawn.stamina01";
                        rw.min_val = 0.0f;
                        rw.max_val = 1.0f;
                        rw.has_range = true;
                        rw.ring_thickness = 9.0f;
                        rw.start_angle_deg = -90.0f;
                        rw.show_value = true;
                        rw.font_size = 22.0f;
                        rw.color = {0.22f, 0.88f, 0.98f, 1.0f};
                        rw.accent = {0.22f, 0.88f, 0.98f, 1.0f};
                        etgt.add_widget(std::move(rw));
                        studio.toast("Added RadialBar (pawn.stamina01) — drag to position & Save Layout!");
                    }
                    if (req.add_text_input) {
                        req.add_text_input = false;
                        renderer::WebUiRuntime::Widget iw{};
                        iw.id = "input_" + std::to_string(etgt.widget_count() + 1u);
                        iw.panel = "main";
                        iw.kind = renderer::WebUiRuntime::WidgetKind::TextInput;
                        iw.x = 760.0f;
                        iw.y = 860.0f;
                        iw.w = 400.0f;
                        iw.h = 44.0f;
                        iw.anchor_x = 0.5f;
                        iw.anchor_y = 1.0f;
                        iw.bind = "player.name";
                        iw.placeholder = "Enter player name...";
                        iw.max_length = 48;
                        iw.font_size = 18.0f;
                        iw.color = {0.95f, 0.97f, 1.0f, 1.0f};
                        iw.accent = {0.24f, 0.86f, 0.98f, 1.0f};
                        etgt.add_widget(std::move(iw));
                        studio.toast("Added TextInput (player.name) — drag to position & Save Layout!");
                    }
                    if (req.add_grid_inventory) {
                        req.add_grid_inventory = false;
                        renderer::WebUiRuntime::Widget gw{};
                        gw.id = "inventory_grid_" + std::to_string(etgt.widget_count() + 1u);
                        gw.panel = "main";
                        gw.kind = renderer::WebUiRuntime::WidgetKind::Grid;
                        gw.x = 1340.0f;
                        gw.y = 560.0f;
                        gw.w = 520.0f;
                        gw.h = 260.0f;
                        gw.anchor_x = 1.0f;
                        gw.anchor_y = 1.0f;
                        gw.bind = "inventory";
                        gw.grid_cols = 3;
                        gw.cell_h = 74.0f;
                        gw.item_gap = 8.0f;
                        gw.allow_drag_swap = true;
                        gw.font_size = 14.0f;
                        gw.color = {0.94f, 0.96f, 1.0f, 1.0f};
                        gw.accent = {0.96f, 0.76f, 0.28f, 1.0f};
                        etgt.add_widget(std::move(gw));
                        studio.toast("Added Inventory Grid (drag-swap + tooltips) — position & Save Layout!");
                    }
                    if (req.add_minimap) {
                        req.add_minimap = false;
                        renderer::WebUiRuntime::Widget mw{};
                        mw.id = "radar_minimap_" + std::to_string(etgt.widget_count() + 1u);
                        mw.panel = "main";
                        mw.kind = renderer::WebUiRuntime::WidgetKind::ViewportTex;
                        mw.x = 1690.0f;
                        mw.y = 32.0f;
                        mw.w = 196.0f;
                        mw.h = 196.0f;
                        mw.anchor_x = 1.0f;
                        mw.anchor_y = 0.0f;
                        mw.bind = "minimap";
                        mw.minimap_range_m = 45.0f;
                        mw.minimap_circular = true;
                        mw.accent = {0.22f, 0.88f, 0.98f, 1.0f};
                        etgt.add_widget(std::move(mw));
                        studio.toast("Added Live Radar Minimap — drag to position & Save Layout!");
                    }
                    if (req.apply_widget_props) {
                        req.apply_widget_props = false;
                        if (auto* sw_w = etgt.widget_mut(etgt.edit_selected_idx())) {
                            // Coalesce continuous inspector scrubber drags into a single clean Undo step!
                            static int s_last_prop_idx = -1;
                            static f32 s_last_prop_t = -10.0f;
                            const bool new_step = (s_last_prop_idx != etgt.edit_selected_idx()) || (time - s_last_prop_t > 0.45f);
                            if (new_step) {
                                etgt.push_layout_undo();
                            }
                            s_last_prop_idx = etgt.edit_selected_idx();
                            s_last_prop_t = time;
                            sw_w->x = req.edit_x;
                            sw_w->y = req.edit_y;
                            sw_w->w = std::max(16.0f, req.edit_w);
                            sw_w->h = std::max(12.0f, req.edit_h);
                            sw_w->anchor_x = std::clamp(req.edit_anchor_x, 0.0f, 1.0f);
                            sw_w->anchor_y = std::clamp(req.edit_anchor_y, 0.0f, 1.0f);
                            sw_w->font_size = std::clamp(req.edit_font_size, 8.0f, 72.0f);
                            etgt.mark_layout_dirty(true);
                        }
                    }

                    // Sync selected widget & Undo/Redo telemetry back into Game UI Studio inspector
                    guis.layout_dirty = etgt.layout_dirty();
                    guis.can_undo_layout = etgt.can_undo_layout();
                    guis.can_redo_layout = etgt.can_redo_layout();
                    guis.undo_count = etgt.layout_undo_count();
                    guis.redo_count = etgt.layout_redo_count();
                    guis.selected_widget_idx = etgt.edit_selected_idx();
                    if (const auto* sw_w = etgt.widget_mut(guis.selected_widget_idx)) {
                        guis.selected_widget_id = sw_w->id;
                        guis.selected_widget_kind = renderer::WebUiRuntime::widget_kind_name(sw_w->kind);
                        guis.selected_widget_panel = sw_w->panel;
                        guis.sel_x = sw_w->x;
                        guis.sel_y = sw_w->y;
                        guis.sel_w = sw_w->w;
                        guis.sel_h = sw_w->h;
                        guis.sel_anchor_x = sw_w->anchor_x;
                        guis.sel_anchor_y = sw_w->anchor_y;
                        guis.sel_font_size = sw_w->font_size;
                    } else {
                        guis.selected_widget_id.clear();
                        guis.selected_widget_kind.clear();
                        guis.selected_widget_panel.clear();
                    }
                }

                // Sync active HTML, manifests & Atlas stats into UI Studio panel
                guis.active_hud_html = hud_ui.source_html_path;
                guis.active_menu_html = web_ui.source_html_path;
                guis.active_hud_manifest = hud_ui.manifest_path;
                guis.active_menu_manifest = web_ui.manifest_path;
                guis.hud_widgets = hud_ui.widget_count();
                guis.menu_widgets = web_ui.widget_count();
                guis.hud_atlas_w = hud_ui.atlas_width();
                guis.hud_atlas_h = hud_ui.atlas_height();
                guis.menu_atlas_w = web_ui.atlas_width();
                guis.menu_atlas_h = web_ui.atlas_height();

                // Drain queued Lua script UI calls (nova.ui_notify / ui_show_panel / ui_world_marker)
                if (!guis.script_ui_queue.empty()) {
                    for (const auto& cmd_ui : guis.script_ui_queue) {
                        using K = craft::Studio::PendingScriptUiCmd::Kind;
                        if (cmd_ui.kind == K::Notify) {
                            hud_ui.push_notification(cmd_ui.a, cmd_ui.b, cmd_ui.c, cmd_ui.scalar, cmd_ui.d);
                        } else if (cmd_ui.kind == K::ShowPanel) {
                            hud_ui.open_panel(cmd_ui.a);
                        } else if (cmd_ui.kind == K::HidePanel) {
                            hud_ui.close_panel(cmd_ui.a);
                        } else if (cmd_ui.kind == K::ClearMarkers) {
                            hud_ui.clear_world_markers();
                        } else if (cmd_ui.kind == K::WorldMarker) {
                            renderer::WebUiRuntime::WorldMarkerInstance wm{};
                            wm.id = cmd_ui.a;
                            wm.template_name = cmd_ui.b.empty() ? std::string("interact") : cmd_ui.b;
                            wm.world_pos = cmd_ui.pos;
                            wm.title = cmd_ui.c;
                            wm.progress01 = cmd_ui.scalar;
                            wm.clamp_to_edge = cmd_ui.flag;
                            wm.show_distance = true;
                            hud_ui.submit_world_marker(std::move(wm));
                        }
                    }
                    guis.script_ui_queue.clear();
                }

                // Auto Hot-Reload watcher (checks every 0.75s when editing HTML in VS Code / Notepad++)
                if (!headless && guis.auto_hot_reload) {
                    static f32 ui_watch_accum = 0.0f;
                    static std::filesystem::file_time_type last_hud_wt{};
                    static std::string last_hud_watched{};
                    ui_watch_accum += dt;
                    if (ui_watch_accum >= 0.75f) {
                        ui_watch_accum = 0.0f;
                        const std::string& watch_p = (guis.target_slot == 0) ? hud_ui.source_html_path : web_ui.source_html_path;
                        if (!watch_p.empty()) {
                            std::error_code wec;
                            if (std::filesystem::exists(watch_p, wec)) {
                                const auto wt = std::filesystem::last_write_time(watch_p, wec);
                                if (!wec) {
                                    if (last_hud_watched != watch_p) {
                                        last_hud_watched = watch_p;
                                        last_hud_wt = wt;
                                    } else if (wt != last_hud_wt) {
                                        last_hud_wt = wt;
                                        renderer::WebUiRuntime& tgt = (guis.target_slot == 0) ? hud_ui : web_ui;
                                        if (tgt.bake_and_load_html(*device, watch_p, webbake_script.string(), guis.target_slot == 0)) {
                                            if (guis.target_slot == 0) tgt.hud_mode = true;
                                            studio.toast("Hot-Reloaded HTML UI -> " + std::filesystem::path(watch_p).filename().string());
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Sync pinned 3D World Markers to live entity positions every frame!
                if (!guis.world_pins.empty()) {
                    hud_ui.clear_world_markers();
                    for (const auto& pin : guis.world_pins) {
                        renderer::WebUiRuntime::WorldMarkerInstance wm{};
                        wm.id = pin.id;
                        wm.template_name = pin.template_name;
                        if (pin.entity_idx >= 0 && static_cast<usize>(pin.entity_idx) < studio.entities.size()) {
                            wm.world_pos = studio.entities[static_cast<usize>(pin.entity_idx)].world_center() + Vec3{0.0f, pin.offset_y, 0.0f};
                        } else {
                            wm.world_pos = pin.fallback_pos;
                        }
                        wm.title = pin.title;
                        wm.progress01 = pin.progress01;
                        wm.icon_path = pin.icon_path;
                        wm.accent = pin.accent;
                        wm.clamp_to_edge = pin.clamp_to_edge;
                        wm.show_distance = true;
                        hud_ui.submit_world_marker(std::move(wm));
                    }
                }
            }

            // Game HUD / Main Menu rendering:
            //   1) Play Mode: draws live over the Play Viewport / Fullscreen.
            //   2) Editor Mode -> Real Canvas Editor: when Game UI Studio's isolated 16:9 Canvas is open,
            //      renders & edits strictly inside `studio.game_ui_studio_.canvas_rect` (ZERO overlap with UI Studio!).
            //   3) Editor Mode -> 3D Viewport Sync: ONLY when `!studio.is_viewport_occluded()` (Split / Floating mode)
            //      so HUD/Menu NEVER bleed over a full-tab docked Studio window!
            bool html_game_menu = false; // Phase H.2: the HUD's own "pause" / "victory" / "gameover" panel
            const bool playing = !studio.editor_mode && !studio.project_hub;
            const bool vp_visible = studio.can_sync_3d_viewport_without_overlap();
            const bool has_real_canvas =
                studio.editor_mode && !studio.project_hub &&
                studio.game_ui_studio_.canvas_visible &&
                studio.game_ui_studio_.canvas_rect.z > 64.0f &&
                studio.game_ui_studio_.canvas_rect.w > 48.0f;

            // Update live HUD camera, Tactical Minimap & automatic Damage Juice once per frame when HUD is loaded
            if (hud_ui.loaded()) {
                if (playing && !hud_was_playing) hud_ui.reset_panels();
                hud_was_playing = playing;
                html_game_menu = playing && studio.sync_game_flow_html_panels(hud_ui);
                if (!playing) hud_ui.hud_interactive = false;

                // Automatic HUD Damage Juice (crimson vignette flash + HP bar shake + numeric pulse on health drop)
                static f32 s_prev_hud_hp = -1.0f;
                const f32 cur_hp = studio.pawn_system().state.health;
                if (s_prev_hud_hp >= 0.0f && cur_hp < s_prev_hud_hp - 0.5f) {
                    const f32 dmg_norm = std::clamp((s_prev_hud_hp - cur_hp) / 35.0f, 0.45f, 1.25f);
                    hud_ui.trigger_damage_flash(dmg_norm);
                    hud_ui.trigger_shake("pawn.health01", dmg_norm);
                    hud_ui.trigger_pulse("pawn.health", dmg_norm);
                }
                s_prev_hud_hp = cur_hp;

                auto feed_hud_world_state = [&](const math::Vec4& reg) {
                    const f32 hw = (reg.z > 1.0f) ? reg.z : static_cast<f32>(std::max(bb.width, 1u));
                    const f32 hh = (reg.w > 1.0f) ? reg.w : static_cast<f32>(std::max(bb.height, 1u));
                    const Mat4 h_view = math::look_at(camera.position, camera.target, camera.up);
                    const Mat4 h_proj = math::perspective(camera.fov_y, hw / std::max(hh, 1.0f), camera.z_near, camera.z_far);
                    hud_ui.set_world_camera(h_proj * h_view, camera.position);
                    const Vec3 mm_fwd = math::normalize(camera.target - camera.position);
                    const f32 mm_yaw = std::atan2(mm_fwd.x, -mm_fwd.z);
                    const Vec3 ppos = playing ? studio.pawn_system().state.feet_pos : camera.position;
                    hud_ui.set_minimap_state(ppos, mm_yaw, studio.collect_minimap_blips());
                };

                // 3D Viewport HUD (Play Mode, OR Split/Floating 3D Sync when Viewport is actually visible!)
                const bool editor_vp_hud =
                    studio.editor_mode && !studio.project_hub && vp_visible &&
                    studio.game_ui_studio_.live_preview_in_editor &&
                    ((studio.game_ui_studio_.target_slot == 0 && studio.is_game_ui_studio_open()) ||
                     !studio.game_ui_studio_.world_pins.empty() ||
                     hud_ui.active_notification_count() > 0u);
                const bool show_vp_hud = playing || editor_vp_hud;
                hud_ui.set_visible(show_vp_hud);
                if (show_vp_hud) {
                    hud_ui.region = (playing && studio.play_fullscreen)
                                        ? math::Vec4{0.0f, 0.0f, 0.0f, 0.0f}
                                        : studio.main_viewport_rect;
                    feed_hud_world_state(hud_ui.region);
                    hud_ui.update_and_draw(ui_overlay, input, web_ui_bindings, bb.width, bb.height, frame_dt);
                } else if (has_real_canvas && studio.game_ui_studio_.target_slot == 0) {
                    feed_hud_world_state(studio.game_ui_studio_.canvas_rect);
                }
            }
            if (!studio.editor_mode && !studio.project_hub && !headless && !html_game_menu) {
                // Phase H.1: Pause / Victory / Game Over menu over the Play view (fullscreen or the viewport)
                const auto ga = studio.draw_game_flow_overlay(
                    ui_overlay, input, studio.play_fullscreen ? math::Vec4{0.0f, 0.0f, 0.0f, 0.0f} : studio.main_viewport_rect,
                    bb.width, bb.height, "NOVA PLAY");
                if (ga == craft::Studio::GameMenuAction::StopPlay) studio.stop_play_mode(world);
            }
            // Main Menu on 3D Viewport (ONLY when 3D Viewport is visible, e.g. Split/Floating, or active fullscreen menu)
            const bool editor_vp_menu =
                studio.editor_mode && !studio.project_hub && vp_visible && web_ui.loaded() &&
                studio.game_ui_studio_.live_preview_in_editor &&
                studio.game_ui_studio_.target_slot == 1 &&
                studio.is_game_ui_studio_open();
            if (editor_vp_menu) {
                const bool saved_vis = web_ui.visible();
                const bool saved_hud = web_ui.hud_mode;
                const math::Vec4 saved_reg = web_ui.region;
                web_ui.region = studio.main_viewport_rect;
                web_ui.hud_mode = true; // preview without stealing Studio ESC/keyboard
                web_ui.set_visible(true);
                web_ui.update_and_draw(ui_overlay, input, web_ui_bindings, bb.width, bb.height, frame_dt);
                web_ui.set_visible(saved_vis);
                web_ui.hud_mode = saved_hud;
                web_ui.region = saved_reg;
            } else if (!(has_real_canvas && studio.game_ui_studio_.target_slot == 1 && !web_ui.visible())) {
                // Keep smooth fade-out animation running right after closing the fullscreen HTML menu
                // (Skipped when Main Menu is only being previewed inside the isolated Real Canvas!)
                web_ui.update_and_draw(ui_overlay, input, web_ui_bindings, bb.width, bb.height, frame_dt);
            }

            // ---- ISOLATED REAL CANVAS EDITOR inside Game UI Studio (ZERO overlap with panels/toolbars!) ----
            studio.game_ui_studio_.layout_capturing_pointer = false;
            if (has_real_canvas) {
                renderer::WebUiRuntime& ctgt = (studio.game_ui_studio_.target_slot == 0) ? hud_ui : web_ui;
                const bool test_isolation = !studio.game_ui_studio_.edit_layout_mode;

                // In Mode: Test, isolate the Real Canvas with a soft dark Frosted Blur Theater Backdrop around it!
                if (test_isolation) {
                    const math::Vec4& cr = studio.game_ui_studio_.canvas_clip_rect;
                    const f32 fw = static_cast<f32>(bb.width);
                    const f32 fh = static_cast<f32>(bb.height);
                    const math::Vec4 dim{0.008f, 0.012f, 0.020f, 0.64f};
                    // 4 surrounding isolation bands (leave the Canvas itself 100% crisp & unobstructed!)
                    if (cr.y > 0.0f) ui_overlay.rect(0.0f, 0.0f, fw, cr.y, dim);
                    if (cr.y + cr.w < fh) ui_overlay.rect(0.0f, cr.y + cr.w, fw, fh - (cr.y + cr.w), dim);
                    if (cr.x > 0.0f) ui_overlay.rect(0.0f, cr.y, cr.x, cr.w, dim);
                    if (cr.x + cr.z < fw) ui_overlay.rect(cr.x + cr.z, cr.y, fw - (cr.x + cr.z), cr.w, dim);
                    // Soft inward glow border around the isolated Test stage
                    ui_overlay.rect_outline(cr.x - 1.0f, cr.y - 1.0f, cr.z + 2.0f, cr.w + 2.0f, 1.5f,
                                            {0.26f, 0.88f, 0.56f, 0.72f});
                }

                if (ctgt.loaded()) {
                    const bool saved_vis = ctgt.visible();
                    const bool saved_hud = ctgt.hud_mode;
                    const bool saved_hint = ctgt.hud_interactive;
                    const math::Vec4 saved_reg = ctgt.region;
                    const math::Vec4 saved_clip = ctgt.clip_region;

                    ctgt.region = studio.game_ui_studio_.canvas_rect;
                    ctgt.clip_region = studio.game_ui_studio_.canvas_clip_rect;
                    ctgt.hud_mode = true; // keep Studio ESC/shortcuts intact & clip cleanly to canvas_clip_rect
                    ctgt.hud_interactive = test_isolation && !studio.game_ui_studio_.canvas_panning;
                    ctgt.set_visible(true);
                    ctgt.update_and_draw(ui_overlay, input, web_ui_bindings, bb.width, bb.height, frame_dt);

                    if (studio.game_ui_studio_.edit_layout_mode) {
                        const bool allow_ed = !studio.game_ui_studio_.canvas_panning;
                        const auto edit_res = ctgt.update_and_draw_layout_editor(ui_overlay, input, bb.width, bb.height, allow_ed);
                        studio.game_ui_studio_.layout_capturing_pointer = edit_res.hovered_any || edit_res.active_drag;
                        if (edit_res.cursor != platform::CursorShape::Arrow) {
                            studio.desired_cursor = edit_res.cursor;
                        }
                    } else if (!ctgt.is_editing_text() && !ctgt.is_rebinding_key()) {
                        // Allow Undo/Redo shortcuts even while inspecting in Test Mode
                        const bool ctrl_h = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);
                        const bool shft_h = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
                        if (ctrl_h && !shft_h && input.was_pressed(platform::Key::Z)) {
                            if (ctgt.undo_layout_edit()) studio.toast("Undid UI layout edit");
                        } else if (ctrl_h && (input.was_pressed(platform::Key::Y) || (shft_h && input.was_pressed(platform::Key::Z)))) {
                            if (ctgt.redo_layout_edit()) studio.toast("Redid UI layout edit");
                        }
                    }

                    ctgt.set_visible(saved_vis);
                    ctgt.hud_mode = saved_hud;
                    ctgt.hud_interactive = saved_hint;
                    ctgt.region = saved_reg;
                    ctgt.clip_region = saved_clip;
                }
            } else if (studio.editor_mode && !studio.project_hub && vp_visible &&
                       studio.game_ui_studio_.edit_layout_mode &&
                       studio.game_ui_studio_.live_preview_in_editor &&
                       studio.is_game_ui_studio_open()) {
                // Fallback direct 3D Viewport layout editing only when Real Canvas isn't shown & Viewport is unobstructed
                renderer::WebUiRuntime& etgt = (studio.game_ui_studio_.target_slot == 0) ? hud_ui : web_ui;
                if (etgt.loaded()) {
                    const math::Vec4 saved_reg = etgt.region;
                    etgt.region = studio.main_viewport_rect;
                    const bool allow_vp_input = !studio.is_pointer_over_floating_ui(input.mouse_x(), input.mouse_y(),
                                                    std::clamp(static_cast<f32>(bb.height) / 1180.0f, 0.72f, 1.40f));
                    const auto edit_res = etgt.update_and_draw_layout_editor(ui_overlay, input, bb.width, bb.height, allow_vp_input);
                    etgt.region = saved_reg;
                    studio.game_ui_studio_.layout_capturing_pointer = edit_res.hovered_any || edit_res.active_drag;
                    if (edit_res.cursor != platform::CursorShape::Arrow) {
                        studio.desired_cursor = edit_res.cursor;
                    }
                }
            }
        }
        if (!standalone_game_mode &&
            (studio.project_hub || studio.editor_mode || (!studio.play_fullscreen && !studio.play_mouse_captured))) {
            window->set_title_bar_drag_region(studio.title_drag_rect.x, studio.title_drag_rect.z, studio.title_drag_rect.w);
            window->set_cursor(studio.desired_cursor);
        } else {
            window->set_title_bar_drag_region(0.0f, 0.0f, 0.0f);
            window->set_cursor(platform::CursorShape::Arrow);
        }
        const std::string desired_title = standalone_game_mode
            ? standalone_cfg.title
            : (studio.project_hub
                ? "NOVA PRISM - Projects"
                : (studio.project_active ? "NOVA PRISM - " + studio.current_project_name + (studio.has_unsaved_changes() ? " *" : "")
                                         : "NOVA PRISM - Studio"));
        if (desired_title != current_window_title) {
            window->set_title(desired_title);
            current_window_title = desired_title;
        }
        if (!headless && !standalone_game_mode) {
            const auto ign = world.rt_ignition_status();
            if (ign.compiling) {
                boot_badge_timer = 8.0f; // keep badge visible until 8s after RT finishes!
            } else if (!studio.project_hub && boot_badge_timer > 0.0f) {
                boot_badge_timer = std::max(0.0f, boot_badge_timer - dt);
            }
            if (ign.compiling || studio.project_hub || boot_badge_timer > 0.0f) {
                const f32 bsc = std::clamp(static_cast<f32>(bb.height) / 1180.0f, 0.72f, 1.40f);
                const std::string badge_txt = ign.compiling
                    ? std::format("ZERO-WAIT BOOT {:.2f}s  |  IGNITING RT CORES ({}T)...",
                                  zero_wait_boot_ms / 1000.0, ign.batch_threads)
                    : std::format("ZERO-WAIT BOOT {:.2f}s  |  PSO {}  |  RT READY ({:.0f}ms)",
                                  zero_wait_boot_ms / 1000.0, ign.cache_hit ? "CACHE HIT" : "WARMED",
                                  ign.rt_compile_ms);
                const f32 bfs = 11.5f * bsc;
                const f32 bw = ui_overlay.measure_text(badge_txt, bfs) + 22.0f * bsc;
                const f32 bh = 26.0f * bsc;
                const f32 bx = std::max(14.0f * bsc, static_cast<f32>(bb.width) - bw - 16.0f * bsc);
                const f32 by = static_cast<f32>(bb.height) - bh - 14.0f * bsc;
                const f32 pulse = ign.compiling ? (0.65f + 0.35f * std::sin(time * 7.0f)) : 1.0f;
                const Vec4 border = ign.compiling
                    ? Vec4{0.98f, 0.72f, 0.22f, 0.85f * pulse}
                    : Vec4{0.22f, 0.90f, 0.62f, 0.80f};
                const Vec4 text_c = ign.compiling
                    ? Vec4{1.0f, 0.86f, 0.45f, 0.98f}
                    : Vec4{0.46f, 0.98f, 0.76f, 0.98f};
                ui_overlay.rect_rounded(bx, by, bw, bh, 7.0f * bsc, {0.04f, 0.06f, 0.09f, 0.90f}, border, 1.3f * bsc);
                ui_overlay.text(bx + 11.0f * bsc, by + (bh - bfs) * 0.5f, badge_txt, bfs, text_c);
            }
        }
        if (show_gpu_profiler && !headless && !studio.project_hub && !smooth_passes.empty() && !studio.has_large_floating_window_open()) {
            std::vector<SmoothPass> active_passes;
            active_passes.reserve(smooth_passes.size());
            for (const auto& sp : smooth_passes) {
                if (sp.ms >= 0.005) active_passes.push_back(sp);
            }
            const auto& show_passes = active_passes.empty() ? smooth_passes : active_passes;
            const auto ws = world.stats();
            const bool ng_on = studio.render_controls.nextgen_pt && !no_rt && device->info().ray_tracing;
            const bool has_vgeo = !ng_on && ws.vgeo_clusters_total > 0;
            const bool has_lights = !ng_on && ws.active_lights > 0;
            const bool has_pt = ng_on || ws.path_traced;
            const f32 psc = std::clamp(static_cast<f32>(bb.height) / 1180.0f, 0.70f, 1.45f);
            const f32 pw = 268.0f * psc;
            const f32 extra_h = ((has_vgeo ? 15.0f : 0.0f) + (has_lights ? 15.0f : 0.0f) + (has_pt ? 15.0f : 0.0f)) * psc;
            const f32 header_h = (ng_on ? 47.0f : 62.0f) * psc + extra_h;
            const bool ed_panels = (studio.editor_mode || !studio.play_fullscreen) && studio.ui_visible && !studio.project_hub;
            const bool has_vp = ed_panels && studio.main_viewport_rect.z > 64.0f && studio.main_viewport_rect.w > 64.0f;
            const f32 vp_left = has_vp ? studio.main_viewport_rect.x : 0.0f;
            const f32 vp_right = has_vp
                ? ((studio.second_viewport_rect.z > 64.0f)
                       ? (studio.second_viewport_rect.x + studio.second_viewport_rect.z)
                       : (studio.main_viewport_rect.x + studio.main_viewport_rect.z))
                : static_cast<f32>(bb.width);
            const f32 vp_top = has_vp ? studio.main_viewport_rect.y : 0.0f;
            const f32 vp_bot = has_vp ? (studio.main_viewport_rect.y + studio.main_viewport_rect.w) : static_cast<f32>(bb.height);
            const f32 pad = 10.0f * psc;
            const f32 px = std::max(vp_left + pad, vp_right - pw - pad);
            // Always sit cleanly below the top toolbar + top-right Render Mode / NextGen PT badges.
            const f32 min_py = has_vp ? (vp_top + 42.0f * psc) : (studio.ui_visible ? 116.0f * psc : 16.0f * psc);
            const f32 avail_rows_h = std::max(80.0f * psc, (vp_bot - min_py - pad) - header_h);
            const f32 row_h = std::clamp(avail_rows_h / std::max(1.0f, static_cast<f32>(show_passes.size())),
                                         13.0f * psc, 18.0f * psc);
            const f32 ph = header_h + static_cast<f32>(show_passes.size()) * row_h + 6.0f * psc;
            const f32 py = min_py;
            ui_overlay.rect_rounded(px, py, pw, ph, 8.0f * psc, {0.05f, 0.06f, 0.09f, 0.88f},
                                    {0.24f, 0.56f, 0.92f, 0.55f}, 1.2f * psc);
            const f64 total_gpu = gpu_stats.summarize().avg_ms;
            ui_overlay.text(px + 10.0f * psc, py + 7.0f * psc,
                            std::format("GPU {:.2f} ms  ({:.0f} fps) [F3]", total_gpu,
                                        total_gpu > 0.05 ? 1000.0 / total_gpu : 0.0),
                            13.0f * psc, {0.55f, 0.85f, 1.0f, 1.0f});
            f32 hy = py + 23.0f * psc;
            if (ng_on) {
                const auto nst = nextgen ? nextgen->stats() : renderer::NextGenStats{};
                ui_overlay.text(px + 10.0f * psc, hy,
                                std::format("Instances {} | Lights {} | Glass {}", nst.instance_count, nst.light_count,
                                            nst.has_dielectric ? "ON" : "OFF"),
                                11.5f * psc, {0.72f, 0.76f, 0.84f, 0.95f});
                hy += 15.0f * psc;
                ui_overlay.text(px + 10.0f * psc, hy,
                                studio.render_controls.nextgen_furnace
                                    ? std::format("NEXTGEN FURNACE (Auto-Ref): {} SPP", nst.accumulated_samples)
                                    : (nst.dlss_rr_active
                                           ? std::format("NEXTGEN DLSS-RR ({} bounces)", settings.pt_max_bounces)
                                           : (settings.pt_denoise
                                                  ? std::format("NEXTGEN SVGF ({} bounces)", settings.pt_max_bounces)
                                                  : std::format("NEXTGEN REF: {} SPP ({}/frame)", nst.accumulated_samples,
                                                                settings.pt_samples_per_frame))),
                                11.5f * psc, {0.32f, 0.94f, 0.76f, 1.0f});
                hy += 15.0f * psc;
            } else {
                ui_overlay.text(px + 10.0f * psc, hy,
                                std::format("Draws {} | Tris {}k | RT {}", ws.draw_calls, (ws.triangles + 500) / 1000,
                                            ws.ray_traced ? "ON" : "OFF"),
                                11.5f * psc, {0.72f, 0.76f, 0.84f, 0.95f});
                hy += 15.0f * psc;
                ui_overlay.text(px + 10.0f * psc, hy,
                                std::format("Culled {} | Auto-LOD {}", ws.culled_draws, ws.lod_draws),
                                11.5f * psc, {0.52f, 0.92f, 0.68f, 0.95f});
                hy += 15.0f * psc;
                if (has_vgeo) {
                    ui_overlay.text(px + 10.0f * psc, hy,
                                    std::format("VGEO {} / {} clusters", ws.vgeo_clusters_drawn, ws.vgeo_clusters_total),
                                    11.5f * psc, {0.36f, 0.92f, 1.0f, 0.98f});
                    hy += 15.0f * psc;
                }
                if (has_lights) {
                    ui_overlay.text(px + 10.0f * psc, hy,
                                    std::format("Lights {} | Cluster Refs {}", ws.active_lights, ws.cluster_light_refs),
                                    11.5f * psc, {1.0f, 0.82f, 0.36f, 0.98f});
                    hy += 15.0f * psc;
                }
                if (has_pt) {
                    ui_overlay.text(px + 10.0f * psc, hy,
                                    std::format("{}: {} SPP ({} bounces)",
                                                settings.pt_denoise ? "REAL-TIME PT" : "RAW REF PT",
                                                ws.pt_samples, settings.pt_max_bounces),
                                    11.5f * psc, {1.0f, 0.42f, 0.78f, 1.0f});
                    hy += 15.0f * psc;
                }
            }
            f32 ry = hy + 3.0f * psc;
            for (const auto& sp : show_passes) {
                const bool hot = sp.ms >= 4.0;
                const bool warm = sp.ms >= 1.5;
                const Vec4 col = hot ? Vec4{1.0f, 0.42f, 0.35f, 1.0f}
                               : warm ? Vec4{1.0f, 0.82f, 0.38f, 1.0f}
                                      : Vec4{0.82f, 0.90f, 0.86f, 0.95f};
                const f32 bar_frac = static_cast<f32>(std::clamp(total_gpu > 0.01 ? sp.ms / total_gpu : 0.0, 0.0, 1.0));
                ui_overlay.rect(px + 10.0f * psc, ry + 13.0f * psc, (pw - 20.0f * psc) * bar_frac, 2.5f * psc,
                                {col.x, col.y, col.z, 0.65f});
                ui_overlay.text(px + 10.0f * psc, ry, sp.name, 11.5f * psc, {0.86f, 0.89f, 0.94f, 0.95f});
                const std::string ms_str = std::format("{:5.2f} ms", sp.ms);
                const f32 msw = ui_overlay.measure_text(ms_str, 11.5f * psc);
                ui_overlay.text(px + pw - msw - 10.0f * psc, ry, ms_str, 11.5f * psc, col);
                ry += row_h;
            }
        }
        // Crisp bottom-center control bar in Fracture Arena Play Mode
        if (!studio.editor_mode && studio.is_fracture_arena_active() && !headless) {
            const f32 hud_sc = std::clamp(static_cast<f32>(bb.height) / 1080.0f, 0.85f, 1.5f);
            const auto& fst = studio.fracture_sys_.stats();
            const std::string bar_txt = std::format(
                "FRACTURE ARENA  |  Clusters: {}  Broken Bonds: {}  |  [LMB] Shoot  [G] 140kg Ball  [Shift+G] 350kg Ball  [X] {:.1f} kg TNT Blast  [K] Reset  [F5] Exit",
                fst.clusters, fst.broken_bonds, studio.fracture_ui_tnt_kg_);
            const f32 fs = 12.5f * hud_sc;
            const f32 tw = ui_overlay.measure_text(bar_txt, fs);
            const f32 bw = tw + 28.0f * hud_sc;
            const f32 bh = 30.0f * hud_sc;
            const f32 bx = (static_cast<f32>(bb.width) - bw) * 0.5f;
            const f32 by = static_cast<f32>(bb.height) - bh - 18.0f * hud_sc;
            ui_overlay.rect_rounded(bx, by, bw, bh, 7.0f * hud_sc, {0.06f, 0.08f, 0.11f, 0.86f}, {0.96f, 0.68f, 0.24f, 0.72f}, 1.2f * hud_sc);
            ui_overlay.text(bx + 14.0f * hud_sc, by + 8.0f * hud_sc, bar_txt, fs, {0.96f, 0.96f, 0.94f, 0.98f});
        }
        if (win_act == craft::WindowAction::Minimize) {
            window->minimize();
            continue;
        } else if (win_act == craft::WindowAction::ToggleMaximize) {
            window->toggle_maximize();
        } else if (win_act == craft::WindowAction::ToggleFullscreen) {
            window->toggle_fullscreen();
        } else if (win_act == craft::WindowAction::Close) {
            window->request_close();
            break;
        }
        studio.os_ui_scale_ = window->display_scale();
        studio.swe_focus_ = camera.position; // the shallow-water window follows the camera on large water
        studio.apply_sky_and_lights(settings, flash_on, dt);
        // Pure RT: every lighting term comes from rays. Raises the per-pixel ray budgets and switches off the
        // screen-space approximations (SSAO, contact AO, colour bleed) that Hybrid RT keeps as fallbacks.
        if (craft::render_mode_of(studio.render_controls) == craft::RenderMode::PureRT && settings.ray_tracing &&
            !settings.path_tracing) {
            settings.rt_shadow_samples = std::max(settings.rt_shadow_samples, 4u);
            settings.rt_gi_rays = 4u;
            settings.rt_gi_distance = std::max(settings.rt_gi_distance, 48.0f);
            settings.rt_reflections = true;
            settings.ssao = 0.0f;
            settings.contact_ao = 0.0f;
            settings.bounce = 0.0f;
        }
        settings.skip_3d_viewport = !headless && !web_ui_active && studio.is_viewport_occluded();
        if (web_ui_active) {
            settings.viewport_rect = {0.0f, 0.0f, 0.0f, 0.0f};
        }
        // AAA Live 3D Optical Bokeh Depth-of-Field behind the HTML menu OR Game UI Studio Mode: Test isolation!
        const bool ui_test_blur = studio.editor_mode && !studio.project_hub &&
                                  studio.game_ui_studio_.canvas_visible && !studio.game_ui_studio_.edit_layout_mode;
        if ((web_ui.open_alpha() > 0.01f && web_ui.transparent_3d_bg) || ui_test_blur) {
            const f32 menu_a = ui_test_blur ? 1.0f : web_ui.open_alpha();
            const f32 target_dof = (ui_test_blur || web_ui.has_overlay_panel_open()) ? 0.92f : 0.42f;
            settings.camera_lens.dof_strength = std::max(settings.camera_lens.dof_strength, target_dof * menu_a);
            settings.camera_lens.focus_distance = 1.6f;
            settings.camera_lens.aperture_fstop = 1.4f;
            settings.camera_lens.gpu_auto_focus = false;
            settings.camera_lens.vignette = std::max(settings.camera_lens.vignette, (ui_test_blur ? 0.52f : 0.36f) * menu_a);
        }

        settings.time = time;
        studio.apply_disintegration_world_settings(settings);
        studio.step_and_submit_explosion_gpu(world, dt);
        if (studio.exp_studio_.chromatic_shock > 0.005f) {
            const f32 cs = studio.exp_studio_.chromatic_shock;
            settings.camera_lens.chromatic_aberration = std::max(settings.camera_lens.chromatic_aberration, cs * 0.72f);
            settings.camera_lens.distortion = std::clamp(settings.camera_lens.distortion - cs * 0.055f, -0.35f, 0.35f);
        }
        // Helper to populate LookDev studio preview items (slot 5 = Right Pane LookDev, slot 6 = Left Pane LookDev)
        auto populate_lookdev_items = [&](renderer::WorldRenderer::StudioPreviewDesc& pdesc, int skip_cam_idx, const Vec3& skip_pos) {
            pdesc.items.reserve(items.size());
            const int def_floor_idx = studio.find_default_floor();
            const u32 def_floor_mesh_id =
                (def_floor_idx >= 0 && static_cast<usize>(def_floor_idx) < studio.entities.size())
                    ? studio.entities[static_cast<usize>(def_floor_idx)].mesh.id
                    : 0u;
            for (const auto& wi : items) {
                if (wi.mesh.id == 0u && !wi.vgeo.valid()) continue;
                if (skip_cam_idx >= 0) {
                    const Vec3 ip{wi.transform.m[3][0], wi.transform.m[3][1], wi.transform.m[3][2]};
                    if (math::length(ip - skip_pos) < 0.05f) continue;
                }
                renderer::WorldRenderer::StudioPreviewItem pi{};
                pi.mesh = wi.mesh;
                pi.vgeo = wi.vgeo;
                pi.vgeo_slice_mask = wi.vgeo_slice_mask;
                if (wi.material.valid()) {
                    pi.material = wi.material;
                } else if (!wi.vgeo.valid()) {
                    pi.material = (def_floor_mesh_id != 0u && wi.mesh.id == def_floor_mesh_id)
                                      ? studio.dual_preview_floor_mat(world)
                                      : studio.dual_preview_clay_mat(world);
                }
                pi.transform = wi.transform;
                pi.two_sided = wi.two_sided;
                pi.uv_tile = std::max(wi.uv_tile.x, 0.01f);
                pdesc.items.push_back(pi);
            }
        };

        // Optional Left Viewport LookDev Mode (Slot 6 when Left Pane is switched to LookDev Studio!)
        if (studio.editor_mode && !studio.project_hub && studio.left_vp_shading_mode == 4u &&
            studio.main_viewport_rect.z > 64.0f && studio.main_viewport_rect.w > 64.0f) {
            renderer::WorldRenderer::StudioPreviewDesc ldesc{};
            ldesc.slot = 6u;
            ldesc.width  = std::clamp(static_cast<u32>(std::round(studio.main_viewport_rect.z)), 128u, 1600u);
            ldesc.height = std::clamp(static_cast<u32>(std::round(studio.main_viewport_rect.w)), 128u, 1080u);
            ldesc.z_far  = std::max(camera.z_far, 260.0f);
            ldesc.camera_pos = camera.position;
            ldesc.camera_target = camera.target;
            ldesc.camera_up = camera.up;
            ldesc.fov_y = camera.fov_y;
            ldesc.transparent_bg = false;
            const int lskip = studio.piloted_camera_entity;
            const Vec3 lskip_pos = (lskip >= 0 && static_cast<usize>(lskip) < studio.entities.size())
                                       ? studio.entities[static_cast<usize>(lskip)].position
                                       : Vec3{1e9f, 1e9f, 1e9f};
            populate_lookdev_items(ldesc, lskip, lskip_pos);
            (void)world.queue_studio_preview(std::move(ldesc));
        }

        // ---- Live Secondary 3D Viewport (Dual 3D: Independent Full Real WorldRenderer OR Fast 3-Point LookDev!)
        if (studio.editor_mode &&
            studio.viewport_layout == craft::Studio::ViewportLayout::DualCam &&
            studio.second_viewport_rect.z > 64.0f && studio.second_viewport_rect.w > 64.0f) {
            const u32 sec_w = std::clamp(static_cast<u32>(std::round(studio.second_viewport_rect.z)), 128u, 1600u);
            const u32 sec_h = std::clamp(static_cast<u32>(std::round(studio.second_viewport_rect.w)), 128u, 1080u);
            const f32 sec_zfar = std::max(studio.recommended_z_far(), 260.0f);

            renderer::Camera sec_cam{};
            sec_cam.z_near = 0.08f;
            sec_cam.z_far  = sec_zfar;
            sec_cam.up     = {0.0f, 1.0f, 0.0f};
            int skip_cam_idx = -1;

            if (studio.second_vp_mode == 0u) {
                // Live Camera Preview through active placed CineCamera!
                if (studio.preview_camera_entity < 0 ||
                    studio.preview_camera_entity >= static_cast<int>(studio.entities.size()) ||
                    studio.entities[static_cast<usize>(studio.preview_camera_entity)].kind != craft::EntityKind::CineCamera) {
                    studio.preview_camera_entity = -1;
                    for (usize ei = 0; ei < studio.entities.size(); ++ei) {
                        if (studio.entities[ei].kind == craft::EntityKind::CineCamera) {
                            studio.preview_camera_entity = static_cast<int>(ei);
                            break;
                        }
                    }
                }
                if (studio.preview_camera_entity >= 0) {
                    const auto& ce = studio.entities[static_cast<usize>(studio.preview_camera_entity)];
                    skip_cam_idx = studio.preview_camera_entity;
                    const Vec3 cf = ce.forward_dir();
                    sec_cam.position = ce.position;
                    sec_cam.target   = ce.position + cf * 6.0f;
                    sec_cam.up       = ce.up_dir();
                    sec_cam.fov_y    = renderer::vertical_fov_from_focal(ce.camera->focal_mm, ce.camera->sensor);
                } else {
                    const Vec3 sf{std::cos(studio.second_cam_pitch) * std::cos(studio.second_cam_yaw),
                                  std::sin(studio.second_cam_pitch),
                                  std::cos(studio.second_cam_pitch) * std::sin(studio.second_cam_yaw)};
                    sec_cam.position = studio.second_cam_pos;
                    sec_cam.target   = studio.second_cam_pos + sf * 6.0f;
                    sec_cam.fov_y    = math::radians(studio.second_cam_fov_deg);
                }
            } else if (studio.second_vp_mode == 1u) {
                // Independent 2nd Free 3D Work Viewport
                const Vec3 sf{std::cos(studio.second_cam_pitch) * std::cos(studio.second_cam_yaw),
                              std::sin(studio.second_cam_pitch),
                              std::cos(studio.second_cam_pitch) * std::sin(studio.second_cam_yaw)};
                sec_cam.position = studio.second_cam_pos;
                sec_cam.target   = studio.second_cam_pos + sf * 6.0f;
                sec_cam.fov_y    = math::radians(studio.second_cam_fov_deg);
            } else {
                // Live 3D Front / Right / Top Reference View centered on selection or orbit pivot!
                const Vec3 ctr = (studio.selected >= 0 && studio.selected < static_cast<int>(studio.entities.size()))
                                     ? studio.entities[static_cast<usize>(studio.selected)].world_center()
                                     : orbit_pivot;
                const f32 d = std::clamp(orbit_dist * 1.45f, 4.5f, 48.0f);
                sec_cam.fov_y  = math::radians(26.0f);
                sec_cam.target = ctr;
                if (studio.second_vp_mode == 2u) {        // Front 3D
                    sec_cam.position = ctr + Vec3{0.0f, 0.25f, d};
                } else if (studio.second_vp_mode == 3u) { // Right 3D
                    sec_cam.position = ctr + Vec3{d, 0.25f, 0.0f};
                } else {                                  // Top 3D
                    sec_cam.position = ctr + Vec3{0.0f, d, 0.01f};
                    sec_cam.up       = Vec3{0.0f, 0.0f, -1.0f};
                }
            }

            const Vec3 skip_pos = (skip_cam_idx >= 0) ? studio.entities[static_cast<usize>(skip_cam_idx)].position : Vec3{1e9f, 1e9f, 1e9f};
            if (studio.second_vp_shading_mode == 4u) {
                // Fast 3-Point Softbox Studio LookDev Preview (Slot 5)
                renderer::WorldRenderer::StudioPreviewDesc pdesc{};
                pdesc.slot = 5u;
                pdesc.width = sec_w;
                pdesc.height = sec_h;
                pdesc.z_far = sec_zfar;
                pdesc.camera_pos = sec_cam.position;
                pdesc.camera_target = sec_cam.target;
                pdesc.camera_up = sec_cam.up;
                pdesc.fov_y = sec_cam.fov_y;
                pdesc.transparent_bg = false;
                populate_lookdev_items(pdesc, skip_cam_idx, skip_pos);
                (void)world.queue_studio_preview(std::move(pdesc));
                (void)world.queue_secondary_view({});
            } else {
                // Real Full-World Scene Render: Physical Sky + Volumetric Clouds + Sun + 4K Shadows + PBR + Wireframe / Clay!
                renderer::WorldRenderer::SecondaryViewDesc sdesc{};
                sdesc.enabled = true;
                sdesc.width   = sec_w;
                sdesc.height  = sec_h;
                sdesc.camera  = sec_cam;
                sdesc.shading = (studio.second_vp_shading_mode == 2u) ? renderer::ViewportShading::Wireframe
                              : (studio.second_vp_shading_mode == 1u) ? renderer::ViewportShading::WireframeOverlay
                                                                      : renderer::ViewportShading::Lit;
                sdesc.clay_override = (studio.second_vp_shading_mode == 3u);
                sdesc.skip_at_pos   = (skip_cam_idx >= 0);
                sdesc.skip_pos      = skip_pos;
                (void)world.queue_secondary_view(sdesc);
            }
        } else {
            (void)world.queue_secondary_view({});
        }
        prof::pop(); // editor_ui
        world.set_streaming_hints(stream_hints);
        prof::push("render");
        if (studio.render_controls.nextgen_pt && !no_rt && device->info().ray_tracing) {
            if (!nextgen) {
                nextgen = std::make_unique<renderer::NextGenRenderer>(*device);
            }
            if (nextgen && nextgen->valid()) {
                renderer::NextGenDebug ndbg{};
                ndbg.white_furnace = studio.render_controls.nextgen_furnace;
                ndbg.dlss_rr = studio.render_controls.nextgen_dlss_rr && !studio.render_controls.nextgen_furnace;
                ndbg.rr_quality = studio.render_controls.nextgen_rr_quality;
                ndbg.mis = studio.render_controls.nextgen_mis == 1u
                               ? renderer::NextGenDebug::Mis::LightSamplingOnly
                               : (studio.render_controls.nextgen_mis == 2u
                                      ? renderer::NextGenDebug::Mis::BsdfSamplingOnly
                                      : renderer::NextGenDebug::Mis::Balanced);
                nextgen->set_debug(ndbg);
                nextgen->render_frame_from_world(world, camera, settings, items, [&](rhi::CommandList& cmd) {
                    ui_overlay.render(cmd);
                });
                const auto nst = nextgen->stats();
                studio.render_controls.nextgen_spp_display = nst.accumulated_samples;
                studio.render_controls.nextgen_dlss_rr_active = nst.dlss_rr_active;
            } else {
                studio.render_controls.nextgen_pt = false;
                studio.render_controls.nextgen_spp_display = 0u;
                studio.render_controls.nextgen_dlss_rr_active = false;
                studio.toast("NextGenRenderer unavailable on this GPU");
                world.render_frame(camera, settings, items, [&](rhi::CommandList& cmd) {
                    ui_overlay.render(cmd);
                });
            }
        } else {
            if (nextgen) {
                nextgen.reset(); // immediately free NextGenRenderer fullscreen targets & TLAS VRAM when toggled OFF!
            }
            studio.render_controls.nextgen_spp_display = 0u;
            studio.render_controls.nextgen_dlss_rr_active = false;
            world.render_frame(camera, settings, items, [&](rhi::CommandList& cmd) {
                ui_overlay.render(cmd);
            });
        }
        prof::pop(); // render
        // NOVA_CPU_PROFILE=1: VRAM by kind every 10 s next to the CPU profile (render item 6).
        if (prof::log_enabled()) {
            static Stopwatch vram_log_timer;
            if (vram_log_timer.elapsed_ms() >= 10000.0) {
                vram_log_timer.reset();
                NOVA_INFO("VRAM", "{}", craft::Studio::vram_breakdown_text(world, *device));
            }
        }
        auto resolve_screenshots_dir = []() -> std::filesystem::path {
#ifdef _WIN32
            if (const char* up = std::getenv("USERPROFILE"); up && *up) {
                return std::filesystem::path(up) / "Pictures" / "NOVA-LuminaRT";
            }
#else
            if (const char* hm = std::getenv("HOME"); hm && *hm) {
                return std::filesystem::path(hm) / "Pictures" / "NOVA-LuminaRT";
            }
#endif
            return std::filesystem::path("screenshots");
        };
        if (studio.open_screenshots_req) {
            studio.open_screenshots_req = false;
            const std::filesystem::path sdir = resolve_screenshots_dir();
            std::error_code ec;
            std::filesystem::create_directories(sdir, ec);
#ifdef _WIN32
            const std::string cmd_open = std::format("explorer.exe \"{}\"", sdir.string());
            std::system(cmd_open.c_str());
#endif
            studio.toast(std::format("Opened folder: {}", sdir.string()));
        }
        if (studio.stream_rec_toggle_req) {
            studio.stream_rec_toggle_req = false;
            if (!video_rec.is_recording()) {
                const auto bbe = device->back_buffer_extent();
                const f32 asp = (settings.viewport_rect.z > 16.0f && settings.viewport_rect.w > 16.0f)
                                    ? (settings.viewport_rect.z / settings.viewport_rect.w)
                                    : (static_cast<f32>(bbe.width) / std::max(static_cast<f32>(bbe.height), 1.0f));
                const u32 rec_w = (std::clamp(bbe.width, 1280u, 2560u) + 1u) & ~1u;
                const u32 rec_h = (std::clamp(static_cast<u32>(std::round(static_cast<f32>(rec_w) / std::max(asp, 0.5f))),
                                              720u, 1440u) + 1u) & ~1u;
                video::StreamRecorderConfig rcfg{};
                const char* mtag = settings.path_tracing ? "PT" : (settings.ray_tracing ? "RT" : "RASTER");
                rcfg.output_path = video::CineStreamRecorder::make_output_filename(mtag);
                rcfg.width = rec_w;
                rcfg.height = rec_h;
                rcfg.fps = 60u;
                rcfg.avg_bitrate_bps = (rec_w >= 2560u) ? 32'000'000u : 22'000'000u;
                rcfg.max_bitrate_bps = (rec_w >= 2560u) ? 56'000'000u : 40'000'000u;
                rcfg.quality = 90u;
                rcfg.smart_static_coalesce = true;
                if (video_rec.start(rcfg) &&
                    world.set_stream_recording(true, rec_w, rec_h, 60.0f,
                                               [&](const u8* rgba, u32 w, u32 h, f64 ts) {
                                                   video_rec.push_frame(rgba, w, h, ts);
                                               })) {
                    studio.stream_rec_active = true;
                    studio.stream_rec_w = rec_w;
                    studio.stream_rec_h = rec_h;
                    studio.toast(std::format("REC STARTED ({}x{} 60fps HW H.264 BT.709) -> Videos\\NOVA-LuminaRT [F4 Stop]",
                                             rec_w, rec_h));
                } else {
                    video_rec.stop();
                    world.set_stream_recording(false, 0, 0, 60.0f, {});
                    studio.stream_rec_active = false;
                    studio.toast("Video Recorder failed to initialize Media Foundation encoder");
                }
            } else {
                world.set_stream_recording(false, 0, 0, 60.0f, {});
                const auto st = video_rec.stop();
                studio.stream_rec_active = false;
                const std::string fname = std::filesystem::path(st.output_path).filename().string();
                const u32 coal_pct = st.frames_captured > 0
                                         ? static_cast<u32>((st.frames_coalesced * 100ull) / st.frames_captured)
                                         : 0u;
                studio.toast(std::format("MP4 Saved ({:.1f} MB | {:.0f}x comp | VFR {}%) -> Videos\\NOVA-LuminaRT\\{}",
                                         static_cast<f64>(st.file_bytes) / (1024.0 * 1024.0), st.compression_ratio,
                                         coal_pct, fname));
            }
        }
        if (video_rec.is_recording()) {
            const auto st = video_rec.stats();
            studio.stream_rec_active = true;
            studio.stream_rec_elapsed = st.elapsed_sec;
            studio.stream_rec_mb = static_cast<f64>(st.file_bytes) / (1024.0 * 1024.0);
            studio.stream_rec_ratio = st.compression_ratio;
            studio.stream_rec_mbps = st.live_mbps;
            studio.stream_rec_coalesced_pct = st.frames_captured > 0
                                                  ? static_cast<u32>((st.frames_coalesced * 100ull) / st.frames_captured)
                                                  : 0u;
        }
        if (studio.raw_screenshot_req) {
            studio.raw_screenshot_req = false;
            const std::filesystem::path sdir = resolve_screenshots_dir();
            renderer::WorldRenderer::RawScreenshotConfig cfg{};
            cfg.output_dir = sdir.string();
            cfg.target_width = 3840u; // True 4K UHD (exact viewport aspect ratio, ZERO UI/HUD/Gizmos!)
            cfg.target_height = 0u;
            cfg.save_png = true;
            cfg.save_hdr = true;
            cfg.save_raw16_ppm = studio.raw_screenshot_deep16;
            cfg.pt_extra_samples = 24u;
            cfg.rt_warmup_frames = 5u;
            const auto cap = world.capture_raw_hd(camera, settings, items, cfg);
            studio.raw_screenshot_deep16 = false;
            if (cap.ok) {
                studio.shutter_flash_timer = 0.28f;
                const std::string png_name = std::filesystem::path(cap.png_path).filename().string();
                const std::string extra = cap.raw16_path.empty() ? "+ RAW .hdr" : "+ RAW .hdr + 48-bit .ppm";
                studio.toast(std::format("4K RAW HD ({}x{} in {:.0f}ms) -> Pictures\\NOVA-LuminaRT\\{} {}",
                                         cap.width, cap.height, cap.elapsed_ms, png_name, extra));
            } else {
                studio.toast("RAW HD Capture failed — check GPU memory / disk permissions");
            }
        }
        if (studio.anim_render_req_) {
            studio.anim_render_req_ = false;
            if (!studio.anim_render_active_) {
                std::error_code ec;
                const std::string tag = std::format("animation_{}", static_cast<long long>(std::time(nullptr)));
                const std::filesystem::path adir = resolve_screenshots_dir() / tag;
                std::filesystem::create_directories(adir, ec);
                studio.anim_render_begin(adir.string());
                if (!studio.render_controls.path_tracing) {
                    studio.toast("Render Animation started - tip: enable Path Tracing (F10) for film quality. Esc cancels");
                }
            }
        }
        if (studio.anim_render_active_) {
            if (studio.anim_render_warm_ > 0) {
                --studio.anim_render_warm_; // let the new frame's pose / TLAS settle before sampling
            } else {
                renderer::WorldRenderer::RawScreenshotConfig cfg{};
                cfg.output_dir = studio.anim_render_dir_;
                cfg.target_width = static_cast<u32>(studio.anim_render_w_);
                cfg.target_height = 0u;
                cfg.save_png = true;
                cfg.save_hdr = false;
                cfg.save_raw16_ppm = false;
                cfg.pt_extra_samples = static_cast<u32>(std::clamp(studio.anim_render_spp_, 1.0, 128.0));
                cfg.rt_warmup_frames = 6u;
                cfg.file_stem = std::format("frame_{:04}", studio.anim_render_cur_);
                const auto cap = world.capture_raw_hd(camera, settings, items, cfg);
                if (!cap.ok) {
                    studio.anim_render_finish(true);
                    studio.toast("Render Animation stopped: frame capture failed (GPU memory / disk?)");
                } else if (studio.anim_render_cur_ >= studio.anim_render_end_) {
                    {
                        std::ofstream bat(std::filesystem::path(studio.anim_render_dir_) / "make_video.bat");
                        bat << "@echo off\r\nffmpeg -framerate "
                            << static_cast<int>(studio.anim_lib_.time.fps)
                            << " -start_number " << studio.anim_render_start_
                            << " -i frame_%%04d.png -c:v libx264 -pix_fmt yuv420p -crf 14 output.mp4\r\npause\r\n";
                    }
                    studio.anim_render_finish(false);
                } else {
                    ++studio.anim_render_cur_;
                    studio.anim_set_frame(static_cast<f64>(studio.anim_render_cur_));
                    studio.anim_render_warm_ = 3;
                }
            }
        }
        if (studio.reference_compare_req) {
            studio.reference_compare_req = false;
            if (!world.ray_tracing_available()) {
                studio.toast("Reference compare needs hardware ray tracing (path-traced reference)");
            } else {
                studio.toast("Rendering real-time + path-traced reference (camera frozen, ~10-60 s)...");
                renderer::WorldRenderer::ReferenceCompareConfig rc{};
                rc.output_dir = (resolve_screenshots_dir() / "reference_compare").string();
                const auto r = world.compare_with_reference(camera, settings, items, rc);
                if (r.ok) {
                    studio.toast(std::format("FLIP {:.3f} (p95 {:.3f}) | bias {:+.2f} EV: shadows {:+.2f}, highlights {:+.2f} -> {}",
                                             r.flip.mean, r.flip.p95, r.bias.overall_ev, r.bias.shadows_ev,
                                             r.bias.highlights_ev, r.report_path));
                } else {
                    studio.toast("Reference compare failed: " + r.error);
                }
            }
        }
        if (device->last_gpu_frame_ms() >= 0.0) {
            gpu_stats.record(device->last_gpu_frame_ms());
            for (const rhi::GpuPassTiming& pt : device->last_gpu_pass_timings()) {
                auto it = std::find_if(smooth_passes.begin(), smooth_passes.end(),
                                       [&](const SmoothPass& s) { return s.name == pt.name; });
                if (it == smooth_passes.end()) {
                    smooth_passes.push_back({pt.name, pt.ms, frame});
                } else {
                    it->ms = it->ms * 0.85 + pt.ms * 0.15;
                    it->last_frame = frame;
                }
            }
            for (auto& sp : smooth_passes) {
                if (sp.last_frame != frame) {
                    sp.ms *= 0.85; // decay skipped passes (e.g. cached shadow_4k / height_ao) toward 0
                }
            }
            if (prof_log_timer.elapsed_ms() >= 2000.0) {
                prof_log_timer.reset();
                std::string line;
                for (const auto& sp : smooth_passes) {
                    if (sp.ms < 0.02) continue;
                    if (!line.empty()) line += " | ";
                    line += std::format("{}:{:.2f}ms", sp.name, sp.ms);
                }
                NOVA_INFO("GPU-Prof", "total {:.2f}ms [{}]", gpu_stats.summarize().avg_ms, line);
            }
        }
        {
            const bool ng_on_p = studio.render_controls.nextgen_pt && !no_rt && device->info().ray_tracing;
            const auto nst_p = (ng_on_p && nextgen) ? nextgen->stats() : renderer::NextGenStats{};
            studio.record_profiler_frame(cpu_stats.summarize().avg_ms, device->last_gpu_frame_ms(),
                                         device->last_gpu_pass_timings(), world.stats(), nst_p, ng_on_p);
        }
        if (title_timer.elapsed_ms() >= 250.0) {
            title_timer.reset();
            const auto c = cpu_stats.summarize();
            if (studio.editor_mode) {
                window->set_title(std::format("NOVA PRISM Studio | {} objects | PRISM-VSM {} | {:.0f} fps (GPU {:.1f} ms) | {}",
                                              studio.entities.size(), world.stats().shadow_cached ? "CACHED" : "LIVE",
                                              c.avg_fps, gpu_stats.summarize().avg_ms, device->info().device_name));
            } else {
                window->set_title(std::format("NOVA Guerrilla [PLAY] | AK {}/{}{} | targets {}/{} | {:.1f} s | {:.0f} fps "
                                              "(GPU {:.1f} ms) | {}",
                                              ammo, kMagSize, reload_timer >= 0.0f ? " RELOADING" : "", down,
                                              targets.size(), round_time, c.avg_fps, gpu_stats.summarize().avg_ms,
                                              device->info().device_name));
            }
        }
