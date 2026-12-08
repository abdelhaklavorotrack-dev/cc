    // =========================================================================
    // NOVA STUDIO 1.0 — TPS / FPS GAME PAWN STUDIO & VISUAL BLUEPRINT GRAPH
    // Features:
    //   - Tab 0: Visual Pawn Blueprint Node Graph (Drag Nodes, Cubic Bezier Wires,
    //            Live Glowing Execution Pulses, Inline Node Inspector, 4 Starter Presets)
    //   - Tab 1: Ultra-Easy Character .glb & External Animation .glb Auto-Retargeter
    //            (24 AnimSlots, Live Skinning Preview, State Machine Status)
    //   - Tab 2: Unified TPS / FPS Spring-Arm Camera & Locomotion Tuning
    //   - Tab 3: Surface Footsteps, Custom WAV Audio Cues & Live Bone Sockets
    // =========================================================================

    void open_pawn_studio(bool dock_split = false) {
        win_pawn_studio_.open = true;
        win_pawn_studio_.minimized = false;
        win_pawn_studio_.z_order = ++floating_z_counter_;
        if (dock_split) {
            dock_window_as_tab(4, true);
        }
    }

    void open_smart_retarget_studio(bool dock_split = true) {
        pawn_ui_.active_tab = 6;
        open_pawn_studio(dock_split);
    }

    // ---- Blueprint hot reload: the last saved / loaded .nova.pawn.json is watched. When it changes on disk
    // (git pull, another tool, a text edit) only its blueprint section is reloaded - live, no restart.
    void watch_blueprint_file(const std::filesystem::path& p) {
        pawn_ui_.bp_file = p;
        std::error_code ec;
        pawn_ui_.bp_file_time = std::filesystem::last_write_time(p, ec);
        pawn_ui_.bp_last_poll = ui_time_sec_;
    }
    void poll_blueprint_hot_reload() {
        if (pawn_ui_.bp_file.empty() || ui_time_sec_ - pawn_ui_.bp_last_poll < 0.75f) return;
        pawn_ui_.bp_last_poll = ui_time_sec_;
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(pawn_ui_.bp_file, ec);
        if (ec || t == pawn_ui_.bp_file_time) return;
        pawn_ui_.bp_file_time = t;
        std::string err;
        if (pawn_sys_.reload_blueprint_from_file(pawn_ui_.bp_file, &err)) {
            pawn_ui_.selected_node = 0;
            pawn_ui_.wiring_from_node = 0;
            close_quick_add();
            toast("Blueprint reloaded: " + pawn_ui_.bp_file.filename().string() + " changed on disk");
        } else {
            toast("Blueprint not reloaded: " + err); // previous graph kept
        }
    }
    void close_quick_add() {
        pawn_ui_.quick_open = false;
        pawn_ui_.quick_filter.clear();
        if (focused_text_id == 9601u) focused_text_id = 0;
    }

    // Uploads the loaded Pawn character's textures, PBR materials, and dynamic skinning meshes to WorldRenderer.
    void sync_pawn_character_to_gpu(renderer::WorldRenderer& world) {
        pawn_gpu_meshes_.clear();
        pawn_gpu_mats_.clear();
        pawn_skin_scratch_.clear();
        if (!pawn_sys_.animator.has_character()) {
            return;
        }
        const renderer::ModelData& md = pawn_sys_.animator.model();
        const auto mat_ids = world.upload_materials(md);

        // Initial normalized skinning evaluation & dynamic GPU mesh upload
        pawn_sys_.evaluate_character_skinning(pawn_skin_scratch_);
        pawn_gpu_meshes_.resize(md.primitives.size());
        pawn_gpu_mats_.resize(md.primitives.size());
        for (usize pi = 0; pi < md.primitives.size(); ++pi) {
            renderer::MeshData dynamic_md = md.primitives[pi].mesh;
            if (pi < pawn_skin_scratch_.size() && pawn_skin_scratch_[pi].size() == dynamic_md.vertices.size()) {
                dynamic_md.vertices = pawn_skin_scratch_[pi];
            }
            pawn_gpu_meshes_[pi] = world.upload_dynamic(dynamic_md);
            const i32 mi = md.primitives[pi].material;
            pawn_gpu_mats_[pi] = (mi >= 0 && static_cast<usize>(mi) < mat_ids.size())
                                     ? mat_ids[static_cast<usize>(mi)]
                                     : renderer::MaterialId{};
        }
        sync_pawn_weapon_to_gpu(world);
    }

    // Uploads the armed pack's weapon mesh (once per path). Called whenever the character is synced.
    void sync_pawn_weapon_to_gpu(renderer::WorldRenderer& world) {
        const std::string& wp = pawn_sys_.weapon_model_path;
        if (wp.empty()) {
            pawn_weapon_parts_.clear();
            pawn_weapon_uploaded_.clear();
            return;
        }
        if (wp == pawn_weapon_uploaded_ && !pawn_weapon_parts_.empty()) return;
        pawn_weapon_parts_.clear();
        pawn_weapon_uploaded_ = wp;
        std::string err;
        auto md = renderer::load_model(std::filesystem::path(wp), &err, 2048);
        if (!md) {
            toast("Weapon model failed: " + err);
            return;
        }
        const auto mat_ids = world.upload_materials(*md);
        pawn_weapon_analysis_ = gameplay::analyze_weapon_mesh(*md);
        const Mat4 align_m = (pawn_weapon_analysis_.valid && !pawn_weapon_analysis_.already_canonical)
                                 ? pawn_weapon_analysis_.align_matrix
                                 : Mat4::identity();
        if (pawn_weapon_analysis_.valid && !pawn_weapon_analysis_.already_canonical) {
            pawn_sys_.weapon_muzzle_local = pawn_weapon_analysis_.muzzle_canonical;
        }
        for (const renderer::ModelPrimitive& prim : md->primitives) {
            PawnWeaponPart part;
            part.mesh = world.upload(prim.mesh);
            part.material = (prim.material >= 0 && static_cast<usize>(prim.material) < mat_ids.size())
                                ? mat_ids[static_cast<usize>(prim.material)]
                                : renderer::MaterialId{};
            part.local = align_m * prim.transform;
            pawn_weapon_parts_.push_back(part);
        }
    }

    // Re-evaluates skeletal skinning and uploads live deformed vertices to GPU!
    void update_pawn_character_skinning(renderer::WorldRenderer& world) {
        NOVA_CPU_SCOPE("pawn_skinning");
        if (!pawn_sys_.animator.has_character() || pawn_gpu_meshes_.empty()) return;
        sync_pawn_weapon_to_gpu(world);
        if (!pawn_sys_.evaluate_character_skinning(pawn_skin_scratch_)) return;
        const usize n = std::min(pawn_gpu_meshes_.size(), pawn_skin_scratch_.size());
        for (usize i = 0; i < n; ++i) {
            if (pawn_gpu_meshes_[i].id != 0 && !pawn_skin_scratch_[i].empty()) {
                world.update_vertices(pawn_gpu_meshes_[i], pawn_skin_scratch_[i]);
            }
        }
    }

    // Pushes live skinned character draw items at world position & body yaw!
    void push_pawn_character_draws(std::vector<renderer::WorldDrawItem>& out, const Vec3& feet_pos,
                                   f32 body_yaw_rad, f32 scale_mul = 1.0f, bool is_selected = false) const {
        if (pawn_gpu_meshes_.empty()) return;
        const Vec3 use_pos = is_pawn_ragdoll_active() ? pawn_ragdoll_feet_ : feet_pos;
        const f32  use_yaw = is_pawn_ragdoll_active() ? pawn_ragdoll_yaw_  : body_yaw_rad;
        // glTF characters face +Z; world forward at yaw=0 is +X -> yaw conversion: atan2(cos(yaw), sin(yaw)) = pi/2 - yaw
        const f32 model_rot_y = std::atan2(std::cos(use_yaw), std::sin(use_yaw));
        const Mat4 xf = math::translate(use_pos) * math::rotate({0.0f, 1.0f, 0.0f}, model_rot_y) *
                        math::scale({scale_mul, scale_mul, scale_mul});
        for (usize i = 0; i < pawn_gpu_meshes_.size(); ++i) {
            if (pawn_gpu_meshes_[i].id == 0) continue;
            renderer::WorldDrawItem di;
            di.mesh = pawn_gpu_meshes_[i];
            di.material = pawn_gpu_mats_[i];
            di.transform = xf;
            di.casts_shadow = true;
            di.selected = is_selected;
            out.push_back(std::move(di));
        }
        // Weapon: in the right hand while armed or in melee combat, on the right thigh while holstered
        if (!pawn_weapon_parts_.empty()) {
            const bool weapon_in_hand = pawn_sys_.animator.is_armed() || pawn_sys_.has_melee_combat();
            const gameplay::PawnSocket* sock =
                pawn_sys_.animator.find_socket(weapon_in_hand ? "WeaponR" : "HolsterR");
            if (sock && sock->resolved_node >= 0) {
                for (const PawnWeaponPart& part : pawn_weapon_parts_) {
                    if (part.mesh.id == 0) continue;
                    renderer::WorldDrawItem di;
                    di.mesh = part.mesh;
                    di.material = part.material;
                    di.transform = xf * sock->world_transform * part.local;
                    di.casts_shadow = true;
                    di.selected = is_selected;
                    out.push_back(std::move(di));
                }
            }
        }
    }

    // World transform of the drawn pistol's muzzle (gun space: barrel +Z, top +Y, meters), false when the pawn
    // has no weapon in hand. Used for the TPS muzzle flash + its light.
    bool pawn_weapon_muzzle_world(const Vec3& feet_pos, f32 body_yaw_rad, Mat4& out) const {
        if (pawn_weapon_parts_.empty() || !pawn_sys_.animator.is_armed()) return false;
        const gameplay::PawnSocket* sock = pawn_sys_.animator.find_socket("WeaponR");
        if (!sock || sock->resolved_node < 0) return false;
        const Vec3 use_pos = is_pawn_ragdoll_active() ? pawn_ragdoll_feet_ : feet_pos;
        const f32 use_yaw = is_pawn_ragdoll_active() ? pawn_ragdoll_yaw_ : body_yaw_rad;
        const f32 model_rot_y = std::atan2(std::cos(use_yaw), std::sin(use_yaw));
        const Mat4 xf = math::translate(use_pos) * math::rotate({0.0f, 1.0f, 0.0f}, model_rot_y);
        if (pawn_weapon_analysis_.valid && !pawn_weapon_analysis_.already_canonical) {
            out = xf * sock->world_transform * math::translate(pawn_sys_.weapon_muzzle_local);
        } else {
            out = xf * sock->world_transform * pawn_weapon_parts_.front().local *
                  math::translate(pawn_sys_.weapon_muzzle_local);
        }
        return true;
    }

    // Plays any PawnAudioEvent through NOVA Spatial AudioWorld (supporting custom user WAVs + built-in Foley!).
    void dispatch_pawn_audio_events(const std::vector<gameplay::PawnAudioEvent>& events) {
        if (events.empty() || !sfx_enabled_) return;
        for (const gameplay::PawnAudioEvent& ev : events) {
            // Custom WAV override if configured by user or Blueprint node
            if (!ev.custom_wav_path.empty()) {
                std::shared_ptr<audio::AudioClip> clip;
                auto it = pawn_wav_cache_.find(ev.custom_wav_path);
                if (it != pawn_wav_cache_.end()) {
                    clip = it->second;
                } else {
                    std::filesystem::path p(ev.custom_wav_path);
                    if (!p.is_absolute()) p = asset_vfs_.root() / p;
                    if (std::filesystem::exists(p)) {
                        clip = load_wav_clip(p);
                        pawn_wav_cache_[ev.custom_wav_path] = clip;
                    }
                }
                if (clip && clip->frame_count() > 0) {
                    audio::AudioSource src{};
                    src.position = ev.position;
                    src.gain = std::clamp(ev.volume, 0.0f, 2.0f);
                    src.pitch = std::clamp(ev.pitch, 0.5f, 2.0f);
                    src.spatial_blend = 1.0f;
                    (void)audio_world_.play(clip, src);
                    continue;
                }
            }
            // Built-in high-quality procedural / stereo fallback cues!
            switch (ev.cue) {
            case gameplay::PawnAudioCue::FootstepLeft:
            case gameplay::PawnAudioCue::FootstepRight: {
                const bool sprinting = ev.volume > 0.85f;
                const f32 pitch_j = (ev.cue == gameplay::PawnAudioCue::FootstepLeft) ? 0.96f : 1.05f;
                play_footstep(ev.position, sprinting, pitch_j);
                break;
            }
            case gameplay::PawnAudioCue::Jump:
                play_footstep(ev.position, true, 1.24f);
                break;
            case gameplay::PawnAudioCue::LandSoft:
                play_footstep(ev.position, false, 0.82f);
                break;
            case gameplay::PawnAudioCue::LandHard:
                play_footstep(ev.position, true, 0.68f);
                break;
            case gameplay::PawnAudioCue::Slide:
                play_footstep(ev.position, true, 0.74f);
                break;
            case gameplay::PawnAudioCue::Reload:
                play_weapon_reload(ev.position);
                break;
            case gameplay::PawnAudioCue::Fire:
                play_weapon_fire(ev.position, 1.0f, ev.volume);
                break;
            case gameplay::PawnAudioCue::CrouchDown:
            case gameplay::PawnAudioCue::StandUp:
            case gameplay::PawnAudioCue::CameraSwitch:
            case gameplay::PawnAudioCue::Interact:
                play_footstep(ev.position, false, ev.cue == gameplay::PawnAudioCue::CameraSwitch ? 1.38f : 1.12f);
                break;
            default:
                break;
            }
        }
    }

    // Forwards clip-synced AnimNotifies (Hitbox, VFX, Custom, BlueprintEvent) to Lua entity scripts (`on_anim_notify`).
    void dispatch_pawn_anim_notifies(const std::vector<gameplay::FiredAnimNotify>& notifies) {
        if (notifies.empty()) return;
        for (const gameplay::FiredAnimNotify& fn : notifies) {
            for (CraftEntity& e : entities) {
                if (!e.script_path.empty() && e.script_enabled) {
                    fire_smart_actor_lua_event(e, "on_anim_notify", fn.event_name, fn.param_float, script_cam_pos_);
                }
            }
        }
    }

    // Loads a character .glb directly into PawnSystem and syncs GPU skinning buffers + active PlayerPawn entity.
    bool load_pawn_character_file(const std::filesystem::path& path, renderer::WorldRenderer& world,
                                  bool keep_existing_anims = false) {
        std::string err;
        const bool want_swap = keep_existing_anims && pawn_sys_.animator.has_character() &&
                               !pawn_sys_.animator.clips().empty();
        const bool ok = want_swap
            ? pawn_sys_.animator.swap_character_glb(path, pawn_sys_.animator.target_height(), &err)
            : pawn_sys_.animator.load_character_glb(path, pawn_sys_.animator.target_height(), &err);
        if (!ok) {
            toast("Pawn Character Load Failed: " + err);
            return false;
        }
        sync_pawn_character_to_gpu(world);
        // Also link the active PlayerPawn entity's source_path so it persists cleanly
        const int pi = find_active_player_pawn();
        if (pi >= 0 && pi < static_cast<int>(entities.size())) {
            entities[static_cast<usize>(pi)].source_path = path.generic_string();
        }
        toast(std::format("{} '{}' ({} bones, {} retargeted clips)!",
                          want_swap ? "Swapped TPS Character ->" : "Pawn Character",
                          pawn_sys_.animator.character_name(),
                          pawn_sys_.animator.detected_humanoid_bone_count(),
                          pawn_sys_.animator.clips().size()));
        return true;
    }

    // Any locomotion manifest (scene "pawn_manifest" key, imported characters): character + clips bound by role +
    // recommended TPS camera, then the same Blueprint / Player Pawn wiring as the built-in TPS pack below.
    bool load_locomotion_pack_file(const std::filesystem::path& mp, renderer::WorldRenderer& world) {
        std::error_code ec;
        if (!std::filesystem::exists(mp, ec)) {
            toast("Character pack not found: " + mp.generic_string());
            return false;
        }
        std::string err;
        if (!pawn_sys_.load_locomotion_pack(mp, &err)) {
            toast("Character pack failed: " + err);
            return false;
        }
        sync_pawn_character_to_gpu(world);
        pawn_sys_.apply_preset(gameplay::PawnPresetTemplate::TpsSideLocomotion);
        pawn_ui_.selected_node = 0;
        const int pi = find_active_player_pawn();
        if (pi >= 0 && pi < static_cast<int>(entities.size())) {
            CraftEntity& pe = entities[static_cast<usize>(pi)];
            pe.source_path = pawn_sys_.animator.character_path();
            pe.pawn->third_person = true;
            pe.pawn->tps_distance = pawn_sys_.camera.tps_distance;
            pe.pawn->walk_speed = pawn_sys_.movement.walk_speed;
        }
        int n = 0;
        for (const auto& b : pawn_sys_.animator.slot_bindings()) n += b.clip_index >= 0 ? 1 : 0;
        toast(std::format("Player character: {} ({} clips, {} slots bound)", pawn_sys_.pawn_name,
                          pawn_sys_.animator.clips().size(), n));
        return true;
    }

    // One-click TPS locomotion pack: character + 12 clips bound to their slots + TPS side camera, strafe and
    // turn-in-place (assets/Animations/TPS_Locomotion/tps_locomotion_manifest.json). No Blueprint wiring.
    bool load_tps_locomotion_pack(renderer::WorldRenderer& world) {
        ensure_vfs_initialized();
        std::vector<std::filesystem::path> candidates;
        if (!asset_vfs_.root().empty()) candidates.push_back(asset_vfs_.root() / "Animations/TPS_Locomotion/tps_locomotion_manifest.json");
        candidates.push_back(std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "Animations/TPS_Locomotion/tps_locomotion_manifest.json");
        candidates.push_back("assets/Animations/TPS_Locomotion/tps_locomotion_manifest.json");
        for (const auto& mp : candidates) {
            std::error_code ec;
            if (!std::filesystem::exists(mp, ec)) continue;
            std::string err;
            if (!pawn_sys_.load_locomotion_pack(mp, &err)) {
                toast("TPS Locomotion Pack failed: " + err);
                return false;
            }
            sync_pawn_character_to_gpu(world);
            // Wire it into the Blueprint: the TPS side-locomotion graph (strafe, turn-in-place, sprint, landing)
            pawn_sys_.apply_preset(gameplay::PawnPresetTemplate::TpsSideLocomotion);
            pawn_ui_.selected_node = 0;
            const int pi = find_active_player_pawn();
            if (pi >= 0 && pi < static_cast<int>(entities.size())) {
                // Play copies the Player Pawn's own settings over the pawn at spawn: keep them in line with the pack
                CraftEntity& pe = entities[static_cast<usize>(pi)];
                pe.source_path = pawn_sys_.animator.character_path();
                pe.pawn->third_person = true;
                pe.pawn->tps_distance = pawn_sys_.camera.tps_distance;
                pe.pawn->walk_speed = pawn_sys_.movement.walk_speed;
            }
            int n = 0;
            for (const auto& b : pawn_sys_.animator.slot_bindings()) n += b.clip_index >= 0 ? 1 : 0;
            toast(std::format("TPS Locomotion ready: {} clips on {} slots | side camera {:.2f} m, shoulder {:.2f} m | strafe + turn-in-place{}",
                              pawn_sys_.animator.clips().size(), n, pawn_sys_.camera.tps_distance, pawn_sys_.camera.tps_shoulder_x,
                              pawn_sys_.animator.has_armed_set() ? " | 1: draw / holster pistol" : ""));
            return true;
        }
        toast("TPS Locomotion Pack not found (assets/Animations/TPS_Locomotion/tps_locomotion_manifest.json)");
        return false;
    }

    // One-click Smart Retarget: applies the built-in TPS Hero + Pistol animation pack onto the CURRENTLY loaded
    // character (without replacing the character's mesh!). Fixes any newly imported T-Pose character immediately!
    bool retarget_tps_pack_to_current_character(renderer::WorldRenderer& world) {
        if (!pawn_sys_.animator.has_character()) {
            toast("Load a target character (.glb / .fbx) first before Smart Retargeting.");
            return false;
        }
        ensure_vfs_initialized();
        std::vector<std::filesystem::path> candidates;
        if (!asset_vfs_.root().empty()) candidates.push_back(asset_vfs_.root() / "Animations/TPS_Locomotion/tps_locomotion_manifest.json");
        candidates.push_back(std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "Animations/TPS_Locomotion/tps_locomotion_manifest.json");
        candidates.push_back("assets/Animations/TPS_Locomotion/tps_locomotion_manifest.json");
        for (const auto& mp : candidates) {
            std::error_code ec;
            if (!std::filesystem::exists(mp, ec)) continue;
            std::string err;
            if (!pawn_sys_.retarget_locomotion_pack(mp, &err)) {
                toast("Smart Retarget failed: " + err);
                return false;
            }
            sync_pawn_character_to_gpu(world);
            pawn_sys_.apply_preset(gameplay::PawnPresetTemplate::TpsSideLocomotion);
            const auto& rep = pawn_sys_.animator.last_retarget_report();
            toast(std::format("Smart Retargeted TPS Pack -> '{}' ({} -> {}, {} clips, hip {:.2f}x)!",
                              pawn_sys_.animator.character_name(),
                              rep.src_pose_label, rep.dst_pose_label,
                              pawn_sys_.animator.clips().size(), rep.hip_scale));
            return true;
        }
        toast("TPS Locomotion Pack not found (assets/Animations/TPS_Locomotion/tps_locomotion_manifest.json)");
        return false;
    }

    // ---- Jolt 5.2 Active Ragdoll + Mouse Spring Grabber (Play Mode [J] + Editor [Simulate] Alt+S!) ----
    [[nodiscard]] static const char* ragdoll_part_label(physics::RagdollPart p) noexcept {
        static constexpr const char* kLabels[physics::kRagdollPartCount] = {
            "Hips", "Spine", "Chest", "Head",
            "LeftUpperArm", "LeftLowerArm", "LeftHand",
            "RightUpperArm", "RightLowerArm", "RightHand",
            "LeftUpperLeg", "LeftLowerLeg", "LeftFoot",
            "RightUpperLeg", "RightLowerLeg", "RightFoot"
        };
        const usize idx = static_cast<usize>(p);
        return idx < physics::kRagdollPartCount ? kLabels[idx] : "Joint";
    }

    [[nodiscard]] bool is_pawn_ragdoll_active() const noexcept {
        return pawn_ragdoll_active_ && pawn_ragdoll_ && pawn_ragdoll_->valid();
    }

    // ---- Player capsule through Jolt (JPH::CharacterVirtual) ----
    // The pawn controller keeps its gameplay logic (input, jumps, crouch, stamina) and hands the actual
    // move to a swept CharacterVirtual: no tunnelling at low FPS or high speed, stairs, slopes, sticking to
    // the floor going downhill, pushing crates. NOVA_LEGACY_PAWN_COLLISION=1 restores the old overlap resolve.
    physics::CharacterId pawn_character_ = physics::kInvalidCharacter;
    f32 pawn_character_height_ = 0.0f;

    [[nodiscard]] static bool pawn_legacy_collision() noexcept {
        static const bool legacy = std::getenv("NOVA_LEGACY_PAWN_COLLISION") != nullptr;
        return legacy;
    }

    gameplay::PawnMoveResult move_pawn_capsule(const Vec3& feet, const Vec3& velocity, f32 dt, f32 height,
                                               const gameplay::PawnMovementConfig& mc) {
        constexpr u32 kMask = physics::kLayerStatic | physics::kLayerDefault;
        if (!rigid_world_.has_character(pawn_character_)) {
            physics::CharacterDesc d{};
            d.feet_position = feet;
            d.radius = mc.capsule_radius;
            d.total_height = height;
            d.step_height = mc.step_up_height;
            d.slope_limit_degrees = 50.0f;
            d.stick_to_floor_distance = std::max(0.35f, mc.step_up_height);
            pawn_character_ = rigid_world_.create_character(d);
            pawn_character_height_ = height;
        }
        if (!rigid_world_.has_character(pawn_character_)) {
            // No physics backend: plain integration, the ground clamp in the controller still applies.
            return {feet + velocity * dt, velocity, {0.0f, 1.0f, 0.0f}, false};
        }
        if (std::abs(height - pawn_character_height_) > 0.02f &&
            rigid_world_.set_character_height(pawn_character_, height, kMask)) {
            pawn_character_height_ = height;
        }
        // The pawn was moved by something else since the last step (spawn, respawn, teleport, terrain clamp,
        // legacy box colliders): put the capsule where the pawn is before sweeping.
        const Vec3 at = rigid_world_.character_state(pawn_character_).feet_position;
        if (math::length(at - feet) > 0.01f) rigid_world_.set_character_position(pawn_character_, feet, false);
        const physics::CharacterState st = rigid_world_.move_character_velocity(
            pawn_character_, dt, velocity, mc.gravity * std::clamp(mc.gravity_scale, 0.1f, 4.0f), kMask);
        return {st.feet_position, st.velocity, st.ground_normal, st.grounded};
    }

    [[nodiscard]] bool is_editor_simulate_active() const noexcept {
        return editor_mode && (physics_sim_in_editor_ || is_pawn_ragdoll_active());
    }

    void stop_pawn_ragdoll() {
        if (pawn_ragdoll_) {
            pawn_ragdoll_->release_grab();
            pawn_ragdoll_.reset();
        }
        pawn_ragdoll_active_ = false;
    }

    void start_editor_simulate(renderer::WorldRenderer& world) {
        if (!editor_mode) return;
        exit_mesh_edit_mode();
        if (!physics_sim_in_editor_) {
            start_editor_physics_sim();
            show_collider_debug = false; // clean photorealistic view during Simulate
        }
        if (!pawn_sys_.animator.has_character()) {
            if (!load_tps_locomotion_pack(world)) {
                toast("SIMULATE ACTIVE (Physics running — load a Pawn character to drag joints)");
                return;
            }
        }
        // Spawn NOVA_MAN ragdoll at the active PlayerPawn Actor's transform (or in front of the Editor camera!)
        Vec3 spawn_feet = pawn_sys_.state.feet_pos;
        f32 spawn_yaw = pawn_sys_.state.body_yaw;
        bool found_pawn = false;
        for (const auto& e : entities) {
            if (e.kind == EntityKind::PlayerPawn && e.visible) {
                spawn_feet = e.position;
                spawn_yaw = math::radians(e.rotation_deg.y);
                found_pawn = true;
                break;
            }
        }
        if (!found_pawn) {
            // Place cleanly on the ground at feet_pos (ensure valid ground height)
            spawn_feet.y = complex_ground_height_at(spawn_feet.x, spawn_feet.z, spawn_feet.y + 1.0f);
        }
        if (!is_pawn_ragdoll_active()) {
            // Push spawn point cleanly out of any nearby wall/obstacle BEFORE spawning the 16 ragdoll capsules
            // so Simulate never starts with torso/limbs embedded inside a wall!
            f32 step_y = spawn_feet.y;
            (void)rigid_world_.resolve_capsule(spawn_feet, 0.38f, pawn_sys_.animator.target_height(),
                                               0.25f, step_y, physics::kLayerStatic, 6u);
            physics::RagdollCreateDesc desc{};
            desc.root_feet_pos = spawn_feet;
            const f32 model_rot_y = std::atan2(std::cos(spawn_yaw), std::sin(spawn_yaw));
            desc.root_rotation = math::axis_angle({0.0f, 1.0f, 0.0f}, model_rot_y);
            desc.height_m = pawn_sys_.animator.target_height();
            desc.total_mass_kg = 78.0f;
            desc.muscle_strength = 0.0f;
            desc.has_custom_rest = true;
            pawn_sys_.animator.extract_ragdoll_rest_positions(desc.rest_part_pos);

            pawn_ragdoll_ = rigid_world_.create_active_ragdoll(desc);
            if (pawn_ragdoll_ && pawn_ragdoll_->valid()) {
                std::array<Vec3, physics::kRagdollPartCount> wpos{};
                std::array<math::Quat, physics::kRagdollPartCount> wrot{};
                pawn_sys_.animator.extract_ragdoll_world_poses(spawn_feet, spawn_yaw, wpos, wrot);
                std::array<physics::RagdollPartPose, physics::kRagdollPartCount> poses{};
                for (usize i = 0; i < physics::kRagdollPartCount; ++i) poses[i] = {wpos[i], wrot[i]};
                pawn_ragdoll_->set_pose(poses, {0.0f, 0.0f, 0.0f});
                pawn_ragdoll_active_ = true;
                pawn_ragdoll_muscle_ = 0.0f;
                pawn_ragdoll_feet_ = spawn_feet;
                pawn_ragdoll_yaw_ = spawn_yaw;
            }
        }
        toast("SIMULATE: Drag any joint with [LMB] | Scroll: Depth | [J] Muscles | [RMB] Fly | [Stop] Reset");
    }

    void stop_editor_simulate(renderer::WorldRenderer& world) {
        stop_pawn_ragdoll();
        if (physics_sim_in_editor_) {
            stop_editor_physics_sim(world, false);
        }
        if (has_pawn_character_gpu()) {
            pawn_sys_.tick_editor_preview(1.0f / 60.0f, pawn_preview_slot());
            update_pawn_character_skinning(world);
        }
        toast("SIMULATE STOPPED — Restored to Editor Pose");
    }

    void cycle_pawn_ragdoll(renderer::WorldRenderer& world, const Vec3& feet_pos, f32 body_yaw, const Vec3& vel) {
        // Ensure a character is loaded and TPS camera is active so the ragdoll is immediately visible
        if (!pawn_sys_.animator.has_character()) {
            if (!load_tps_locomotion_pack(world)) return;
        }
        if (!gameplay::is_third_person(pawn_sys_.camera.perspective)) {
            pawn_sys_.camera.perspective = gameplay::CameraPerspective::ThirdPersonRight;
            pawn_sys_.camera.preferred_tps = gameplay::CameraPerspective::ThirdPersonRight;
        }
        if (!is_pawn_ragdoll_active()) {
            // 1st press: Limp Ragdoll (muscle = 0.0) starting from exact live animation pose!
            Vec3 safe_feet = feet_pos;
            f32 step_y = safe_feet.y;
            (void)rigid_world_.resolve_capsule(safe_feet, 0.36f, pawn_sys_.animator.target_height(),
                                               0.25f, step_y, physics::kLayerStatic, 6u);
            physics::RagdollCreateDesc desc{};
            desc.root_feet_pos = safe_feet;
            const f32 model_rot_y = std::atan2(std::cos(body_yaw), std::sin(body_yaw));
            desc.root_rotation = math::axis_angle({0.0f, 1.0f, 0.0f}, model_rot_y);
            desc.height_m = pawn_sys_.animator.target_height();
            desc.total_mass_kg = 78.0f;
            desc.muscle_strength = 0.0f;
            desc.has_custom_rest = true;
            pawn_sys_.animator.extract_ragdoll_rest_positions(desc.rest_part_pos);

            pawn_ragdoll_ = rigid_world_.create_active_ragdoll(desc);
            if (!pawn_ragdoll_ || !pawn_ragdoll_->valid()) {
                toast("Active Ragdoll failed to initialize in Jolt Physics");
                return;
            }
            std::array<Vec3, physics::kRagdollPartCount> wpos{};
            std::array<math::Quat, physics::kRagdollPartCount> wrot{};
            pawn_sys_.animator.extract_ragdoll_world_poses(safe_feet, body_yaw, wpos, wrot);
            std::array<physics::RagdollPartPose, physics::kRagdollPartCount> poses{};
            for (usize i = 0; i < physics::kRagdollPartCount; ++i) {
                poses[i] = {wpos[i], wrot[i]};
            }
            pawn_ragdoll_->set_pose(poses, vel);
            pawn_ragdoll_active_ = true;
            pawn_ragdoll_muscle_ = 0.0f;
            pawn_ragdoll_feet_ = safe_feet;
            pawn_ragdoll_yaw_ = body_yaw;
            toast("RAGDOLL: LIMP (J: Active Muscles / Stand Up | Hold LMB: Grab & Lift | Scroll: Distance)");
        } else if (pawn_ragdoll_muscle_ < 0.2f) {
            // 2nd press: Active Euphoria Ragdoll (muscle = 0.38)
            pawn_ragdoll_muscle_ = 0.38f;
            pawn_ragdoll_->set_muscle_strength(pawn_ragdoll_muscle_);
            toast("RAGDOLL: ACTIVE MUSCLES 38% (J: Stand Up | Hold LMB: Grab & Lift)");
        } else {
            // 3rd press: Smooth Physical Get-Up Blend from exact floor pose -> standing locomotion (ZERO pop!)
            const auto bs = pawn_ragdoll_->compute_balance();
            std::array<physics::RagdollPartPose, physics::kRagdollPartCount> final_poses{};
            pawn_ragdoll_->get_pose(final_poses);
            std::array<Vec3, physics::kRagdollPartCount> rpos{};
            std::array<math::Quat, physics::kRagdollPartCount> rrot{};
            for (usize i = 0; i < physics::kRagdollPartCount; ++i) {
                rpos[i] = final_poses[i].position;
                rrot[i] = final_poses[i].rotation;
            }
            // Detect Face-Up vs Face-Down from chest forward axis (+Z rotated by chest quaternion)
            const math::Quat& cq = rrot[static_cast<usize>(physics::RagdollPart::Chest)];
            const f32 chest_fwd_y = 2.0f * (cq.y * cq.z - cq.w * cq.x);
            const bool face_up = (chest_fwd_y >= 0.0f);
            const Vec3 stand_feet{bs.com.x, complex_ground_height_at(bs.com.x, bs.com.z, bs.com.y + 0.5f), bs.com.z};
            stop_pawn_ragdoll();
            pawn_sys_.state.feet_pos = stand_feet;
            pawn_sys_.state.velocity = {0.0f, 0.0f, 0.0f};
            pawn_sys_.animator.start_ragdoll_getup_blend(stand_feet, pawn_sys_.state.body_yaw, rpos, rrot, 0.72f);
            toast(face_up ? "GET-UP BLEND (Face Up) — Smooth Stand Up" : "GET-UP BLEND (Face Down) — Smooth Stand Up");
        }
    }

    // Explicit limp death ragdoll for gameplay kills (no debug cycle toasts, always starts limp).
    bool start_player_death_ragdoll(renderer::WorldRenderer& world, const Vec3& feet_pos, f32 body_yaw, const Vec3& vel) {
        if (!pawn_sys_.animator.has_character()) {
            if (!load_tps_locomotion_pack(world)) return false;
        }
        if (!gameplay::is_third_person(pawn_sys_.camera.perspective)) {
            pawn_sys_.camera.perspective = gameplay::CameraPerspective::ThirdPersonRight;
            pawn_sys_.camera.preferred_tps = gameplay::CameraPerspective::ThirdPersonRight;
        }
        if (is_pawn_ragdoll_active()) {
            pawn_ragdoll_muscle_ = 0.0f;
            pawn_ragdoll_->set_muscle_strength(0.0f);
            return true;
        }
        physics::RagdollCreateDesc desc{};
        desc.root_feet_pos = feet_pos;
        const f32 model_rot_y = std::atan2(std::cos(body_yaw), std::sin(body_yaw));
        desc.root_rotation = math::axis_angle({0.0f, 1.0f, 0.0f}, model_rot_y);
        desc.height_m = pawn_sys_.animator.target_height();
        desc.total_mass_kg = 78.0f;
        desc.muscle_strength = 0.0f;
        desc.has_custom_rest = true;
        pawn_sys_.animator.extract_ragdoll_rest_positions(desc.rest_part_pos);
        pawn_ragdoll_ = rigid_world_.create_active_ragdoll(desc);
        if (!pawn_ragdoll_ || !pawn_ragdoll_->valid()) {
            pawn_ragdoll_.reset();
            return false;
        }
        std::array<Vec3, physics::kRagdollPartCount> wpos{};
        std::array<math::Quat, physics::kRagdollPartCount> wrot{};
        pawn_sys_.animator.extract_ragdoll_world_poses(feet_pos, body_yaw, wpos, wrot);
        std::array<physics::RagdollPartPose, physics::kRagdollPartCount> poses{};
        for (usize i = 0; i < physics::kRagdollPartCount; ++i) poses[i] = {wpos[i], wrot[i]};
        pawn_ragdoll_->set_pose(poses, vel);
        pawn_ragdoll_active_ = true;
        pawn_ragdoll_muscle_ = 0.0f;
        pawn_ragdoll_feet_ = feet_pos;
        pawn_ragdoll_yaw_ = body_yaw;
        return true;
    }

    // Smoothly stands the player back up from ragdoll into live locomotion (explicit, single step).
    void recover_player_from_ragdoll() {
        if (!is_pawn_ragdoll_active()) return;
        const auto bs = pawn_ragdoll_->compute_balance();
        std::array<physics::RagdollPartPose, physics::kRagdollPartCount> final_poses{};
        pawn_ragdoll_->get_pose(final_poses);
        std::array<Vec3, physics::kRagdollPartCount> rpos{};
        std::array<math::Quat, physics::kRagdollPartCount> rrot{};
        for (usize i = 0; i < physics::kRagdollPartCount; ++i) {
            rpos[i] = final_poses[i].position;
            rrot[i] = final_poses[i].rotation;
        }
        const Vec3 stand_feet{bs.com.x, complex_ground_height_at(bs.com.x, bs.com.z, bs.com.y + 0.5f), bs.com.z};
        stop_pawn_ragdoll();
        pawn_sys_.state.feet_pos = stand_feet;
        pawn_sys_.state.velocity = {0.0f, 0.0f, 0.0f};
        pawn_sys_.animator.start_ragdoll_getup_blend(stand_feet, pawn_sys_.state.body_yaw, rpos, rrot, 0.72f);
    }

    // Trigger Euphoria Hit Reaction (bullet impact / shove / blast) on a specific body part!
    void trigger_pawn_hit_reaction(renderer::WorldRenderer& world, const Vec3& feet_pos, f32 body_yaw, const Vec3& vel,
                                   physics::RagdollPart hit_part, const Vec3& impulse_ns) {
        if (!pawn_sys_.animator.has_character()) {
            if (!load_tps_locomotion_pack(world)) return;
        }
        if (!gameplay::is_third_person(pawn_sys_.camera.perspective) && !editor_mode) {
            pawn_sys_.camera.perspective = gameplay::CameraPerspective::ThirdPersonRight;
            pawn_sys_.camera.preferred_tps = gameplay::CameraPerspective::ThirdPersonRight;
        }
        if (!is_pawn_ragdoll_active()) {
            Vec3 safe_feet = feet_pos;
            f32 step_y = safe_feet.y;
            (void)rigid_world_.resolve_capsule(safe_feet, 0.36f, pawn_sys_.animator.target_height(),
                                               0.25f, step_y, physics::kLayerStatic, 6u);
            physics::RagdollCreateDesc desc{};
            desc.root_feet_pos = safe_feet;
            const f32 model_rot_y = std::atan2(std::cos(body_yaw), std::sin(body_yaw));
            desc.root_rotation = math::axis_angle({0.0f, 1.0f, 0.0f}, model_rot_y);
            desc.height_m = pawn_sys_.animator.target_height();
            desc.total_mass_kg = 78.0f;
            desc.muscle_strength = 0.48f; // Active Euphoria balance!
            desc.has_custom_rest = true;
            pawn_sys_.animator.extract_ragdoll_rest_positions(desc.rest_part_pos);

            pawn_ragdoll_ = rigid_world_.create_active_ragdoll(desc);
            if (!pawn_ragdoll_ || !pawn_ragdoll_->valid()) return;
            std::array<Vec3, physics::kRagdollPartCount> wpos{};
            std::array<math::Quat, physics::kRagdollPartCount> wrot{};
            pawn_sys_.animator.extract_ragdoll_world_poses(safe_feet, body_yaw, wpos, wrot);
            std::array<physics::RagdollPartPose, physics::kRagdollPartCount> poses{};
            for (usize i = 0; i < physics::kRagdollPartCount; ++i) poses[i] = {wpos[i], wrot[i]};
            pawn_ragdoll_->set_pose(poses, vel);
            pawn_ragdoll_active_ = true;
            pawn_ragdoll_muscle_ = 0.48f;
            pawn_ragdoll_feet_ = safe_feet;
            pawn_ragdoll_yaw_ = body_yaw;
        } else if (pawn_ragdoll_muscle_ < 0.2f) {
            pawn_ragdoll_muscle_ = 0.45f;
            pawn_ragdoll_->set_muscle_strength(pawn_ragdoll_muscle_);
        }
        pawn_ragdoll_->apply_impulse_center(hit_part, impulse_ns);
        toast(std::string("HIT REACTION [") + ragdoll_part_label(hit_part) + "] — Euphoria Balance & Stepping Active");
    }

    void step_pawn_ragdoll(renderer::WorldRenderer& world, const Vec3& cam_pos, const Vec3& cam_fwd,
                           bool lmb_down, bool lmb_pressed, f32 wheel_delta, Vec3& out_com,
                           f32 dt = 1.0f / 60.0f, bool external_grab = false) {
        if (!is_pawn_ragdoll_active()) return;
        const f32 safe_dt = std::clamp(dt, 0.0005f, 0.05f);

        // Mouse Spring Grabber (Play Mode FPS/TPS center-ray; in Editor Simulate, viewport 2D cursor drives it!)
        if (!external_grab) {
            if (lmb_pressed) {
                const auto hit = pawn_ragdoll_->grab_ray(cam_pos, cam_fwd, 14.0f);
                if (hit.hit) {
                    pawn_ragdoll_grab_dist_ = std::clamp(hit.distance, 1.2f, 10.0f);
                    toast(std::string("Grabbed: ") + ragdoll_part_label(hit.part));
                }
            }
            if (lmb_down && pawn_ragdoll_->is_grabbed()) {
                pawn_ragdoll_grab_dist_ = std::clamp(pawn_ragdoll_grab_dist_ + wheel_delta * 0.45f, 1.0f, 10.0f);
                const Vec3 target = cam_pos + cam_fwd * pawn_ragdoll_grab_dist_;
                pawn_ragdoll_->update_grab(target, 1400.0f, 110.0f, 3000.0f);
            } else if (!lmb_down && pawn_ragdoll_->is_grabbed()) {
                pawn_ragdoll_->release_grab();
            }
        }

        // If Active Muscles > 0, drive PD motors + Euphoria balance/capture-point stepping reflexes!
        if (pawn_ragdoll_muscle_ > 0.02f) {
            std::array<Vec3, physics::kRagdollPartCount> wpos{};
            std::array<math::Quat, physics::kRagdollPartCount> wrot{};
            pawn_sys_.animator.extract_ragdoll_world_poses(pawn_ragdoll_feet_, pawn_ragdoll_yaw_, wpos, wrot);
            std::array<physics::RagdollPartPose, physics::kRagdollPartCount> target_poses{};
            for (usize i = 0; i < physics::kRagdollPartCount; ++i) target_poses[i] = {wpos[i], wrot[i]};
            pawn_ragdoll_->drive_to_pose(target_poses);
            const auto cur_bs = pawn_ragdoll_->compute_balance();
            const f32 gy = complex_ground_height_at(cur_bs.com.x, cur_bs.com.z, cur_bs.com.y + 0.5f);
            pawn_ragdoll_->apply_euphoria_balance(safe_dt, gy);
        }

        // Read back Jolt simulated transforms -> Temporal Smoothing (eliminates 60Hz-vs-450Hz judder!) -> GPU Skinning!
        std::array<physics::RagdollPartPose, physics::kRagdollPartCount> sim_poses{};
        pawn_ragdoll_->get_pose(sim_poses);

        const auto bs = pawn_ragdoll_->compute_balance();
        out_com = bs.com;

        static const physics::ActiveRagdoll* s_last_rag_ptr = nullptr;
        static std::array<physics::RagdollPartPose, physics::kRagdollPartCount> s_filtered_poses{};
        const bool reset_filter = (s_last_rag_ptr != pawn_ragdoll_.get());
        if (reset_filter) {
            s_filtered_poses = sim_poses;
            s_last_rag_ptr = pawn_ragdoll_.get();
        } else if (bs.max_part_speed > 0.045f || pawn_ragdoll_->is_grabbed()) {
            // Smooth frame-rate-independent interpolation between 60Hz Jolt steps at high FPS (zero subtle vibration!)
            const f32 alpha = 1.0f - std::exp(-38.0f * safe_dt);
            for (usize i = 0; i < physics::kRagdollPartCount; ++i) {
                s_filtered_poses[i].position = math::lerp(s_filtered_poses[i].position, sim_poses[i].position, alpha);
                const math::Quat& a = s_filtered_poses[i].rotation;
                math::Quat b = sim_poses[i].rotation;
                if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f) {
                    b = {-b.x, -b.y, -b.z, -b.w};
                }
                math::Quat q{
                    a.x + (b.x - a.x) * alpha,
                    a.y + (b.y - a.y) * alpha,
                    a.z + (b.z - a.z) * alpha,
                    a.w + (b.w - a.w) * alpha
                };
                s_filtered_poses[i].rotation = math::normalize(q);
            }
        } else {
            // Resting deadzone: freeze sub-millimeter solver noise once settled on the floor
            const f32 settle_alpha = 1.0f - std::exp(-8.0f * safe_dt);
            for (usize i = 0; i < physics::kRagdollPartCount; ++i) {
                const Vec3 dp = sim_poses[i].position - s_filtered_poses[i].position;
                const f32 d_pos = std::sqrt(dp.x * dp.x + dp.y * dp.y + dp.z * dp.z);
                if (d_pos > 0.004f) {
                    s_filtered_poses[i].position = math::lerp(s_filtered_poses[i].position, sim_poses[i].position, settle_alpha);
                }
                const math::Quat& a = s_filtered_poses[i].rotation;
                math::Quat b = sim_poses[i].rotation;
                f32 dot_q = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
                if (dot_q < 0.0f) {
                    b = {-b.x, -b.y, -b.z, -b.w};
                    dot_q = -dot_q;
                }
                if (dot_q < 0.9996f) { // > ~1.6 deg
                    math::Quat q{
                        a.x + (b.x - a.x) * settle_alpha,
                        a.y + (b.y - a.y) * settle_alpha,
                        a.z + (b.z - a.z) * settle_alpha,
                        a.w + (b.w - a.w) * settle_alpha
                    };
                    s_filtered_poses[i].rotation = math::normalize(q);
                }
            }
        }

        std::array<Vec3, physics::kRagdollPartCount> rpos{};
        std::array<math::Quat, physics::kRagdollPartCount> rrot{};
        for (usize i = 0; i < physics::kRagdollPartCount; ++i) {
            rpos[i] = s_filtered_poses[i].position;
            rrot[i] = s_filtered_poses[i].rotation;
        }
        pawn_sys_.animator.apply_ragdoll_world_poses(pawn_ragdoll_feet_, pawn_ragdoll_yaw_, rpos, rrot);
        update_pawn_character_skinning(world);
    }

    // Main Dockable / Chrome-Tabbed / Floating Window: NOVA PAWN STUDIO & BLUEPRINT GRAPH
    void draw_pawn_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                 const platform::Input& input, f32 sc, bool focused, bool lmb_dbl) {
        const auto& theme = renderer::kNovaStudioTheme;
        const Vec4 col_bg      = theme.well;
        const Vec4 col_card    = theme.card;
        const Vec4 col_hover   = theme.card_hover;
        const Vec4 col_border  = theme.border;
        const Vec4 col_text    = theme.text;
        const Vec4 col_muted   = theme.muted_text;
        const Vec4 col_accent  = theme.accent;
        const Vec4 col_green   = theme.positive;
        const Vec4 col_amber   = theme.warning;
        const Vec4 col_danger  = theme.danger;
        const Vec4 col_violet  = Vec4{0.68f, 0.42f, 1.00f, 1.0f};
        const Vec4 col_cyan    = Vec4{0.20f, 0.88f, 0.94f, 1.0f};

        const std::string win_title = std::format("NOVA Pawn Studio  —  {}  [{}]",
                                                  pawn_sys_.pawn_name,
                                                  gameplay::to_string(pawn_sys_.camera.perspective));
        if (!uictx.begin_floating_window(win_pawn_studio_, win_title, renderer::UiIcon::Gamepad, col_accent,
                                         floating_z_counter_, focused, lmb_dbl, 0.0f)) {
            return;
        }

        const f32 cx = uictx.x;
        const f32 cy = uictx.y;
        const f32 cw = uictx.w;
        const f32 ch = std::max(300.0f * sc, (win_pawn_studio_.y + win_pawn_studio_.h) * sc - cy - 6.0f * sc);
        const f32 mx = uictx.mx;
        const f32 my = uictx.my;
        const bool lmb_p = uictx.lmb_press && !uictx.blocked;
        const bool lmb_d = uictx.lmb_down;
        const bool lmb_r = !uictx.lmb_down;
        const bool rmb_d = input.is_down(platform::MouseButton::Right);

        auto hit = [&](f32 x, f32 y, f32 w, f32 h) -> bool {
            return !uictx.blocked && mx >= x && mx <= x + w && my >= y && my <= y + h;
        };

        auto pill_btn = [&](f32 x, f32 y, f32 w, f32 h, std::string_view lbl, bool active, const Vec4& acc,
                            f32 fsz = 11.0f) -> bool {
            const bool hov = hit(x, y, w, h);
            const Vec4 fill = active ? renderer::ui_tint(col_card, acc, 0.32f)
                                     : (hov ? col_hover : col_card);
            const Vec4 bdr  = active ? acc : (hov ? theme.border_strong : col_border);
            ui.rect_rounded(x, y, w, h, 5.0f * sc, fill, bdr, 1.0f * sc);
            const std::string fit = renderer::ui_fit_label(ui, lbl, fsz * sc, std::max(10.0f * sc, w - 10.0f * sc));
            const f32 tw = ui.measure_text(fit, fsz * sc);
            ui.text(x + (w - tw) * 0.5f, uictx.text_y(y, h, fsz * sc), fit, fsz * sc, active ? col_text : (hov ? col_text : col_muted));
            return hov && lmb_p;
        };

        auto slider_row = [&](int sid, f32 x, f32 y, f32 w, f32 h, std::string_view lbl, f32& val,
                              f32 mn, f32 mxv, const Vec4& acc, const char* fmt) -> bool {
            const bool hov = hit(x, y, w, h);
            if (hov && lmb_p) pawn_ui_.active_slider = sid;
            if (!lmb_d && pawn_ui_.active_slider == sid) pawn_ui_.active_slider = -1;
            const bool dragging = (pawn_ui_.active_slider == sid && lmb_d);
            bool changed = false;
            if (dragging) {
                const f32 t = std::clamp((mx - (x + 4.0f * sc)) / std::max(w - 8.0f * sc, 1.0f), 0.0f, 1.0f);
                const f32 nv = mn + t * (mxv - mn);
                if (std::abs(nv - val) > 1e-5f) { val = nv; changed = true; }
            }
            const f32 frac = std::clamp((val - mn) / std::max(mxv - mn, 1e-5f), 0.0f, 1.0f);
            ui.rect_rounded(x, y, w, h, 4.0f * sc, col_bg, dragging ? acc : col_border, 1.0f * sc);
            if (frac > 0.002f) {
                ui.rect_rounded(x + 1.0f * sc, y + 1.0f * sc, std::max(4.0f * sc, (w - 2.0f * sc) * frac),
                                h - 2.0f * sc, 3.0f * sc, renderer::ui_alpha(acc, dragging ? 0.45f : 0.28f));
            }
            char vbuf[64]{};
            std::snprintf(vbuf, sizeof(vbuf), fmt, static_cast<double>(val));
            ui.text(x + 7.0f * sc, uictx.text_y(y, h, 10.5f * sc), lbl, 10.5f * sc, col_text);
            const f32 vw = ui.measure_text(vbuf, 10.5f * sc);
            ui.text(x + w - vw - 7.0f * sc, uictx.text_y(y, h, 10.5f * sc), vbuf, 10.5f * sc, acc);
            return changed;
        };

        auto pin_color = [&](gameplay::BpPinType t) -> Vec4 {
            switch (t) {
            case gameplay::BpPinType::Exec:     return Vec4{0.96f, 0.98f, 1.00f, 1.0f};
            case gameplay::BpPinType::Bool:     return Vec4{0.96f, 0.30f, 0.36f, 1.0f};
            case gameplay::BpPinType::Float:    return Vec4{0.28f, 0.92f, 0.48f, 1.0f};
            case gameplay::BpPinType::Vec3:     return Vec4{0.98f, 0.78f, 0.24f, 1.0f};
            case gameplay::BpPinType::String:   return Vec4{0.92f, 0.38f, 0.88f, 1.0f};
            case gameplay::BpPinType::AnimSlot: return col_cyan;
            case gameplay::BpPinType::AudioCue: return col_amber;
            default:                            return col_muted;
            }
        };

        auto cat_color = [&](gameplay::BpNodeCategory c) -> Vec4 {
            switch (c) {
            case gameplay::BpNodeCategory::Event:     return Vec4{0.82f, 0.20f, 0.26f, 1.0f};
            case gameplay::BpNodeCategory::Flow:      return Vec4{0.44f, 0.50f, 0.62f, 1.0f};
            case gameplay::BpNodeCategory::Camera:    return col_violet;
            case gameplay::BpNodeCategory::Movement:  return col_accent;
            case gameplay::BpNodeCategory::Animation: return col_cyan;
            case gameplay::BpNodeCategory::AudioFx:   return col_amber;
            case gameplay::BpNodeCategory::Variable:  return col_green;
            case gameplay::BpNodeCategory::Ui:        return Vec4{0.92f, 0.46f, 0.72f, 1.0f};
            default:                                  return col_accent;
            }
        };

        auto draw_bezier_wire = [&](Vec2 p0, Vec2 p1, const Vec4& col, f32 thick, f32 pulse,
                                    const Vec4* col_end = nullptr) {
            const f32 span = std::max(46.0f * sc, std::abs(p1.x - p0.x) * 0.52f);
            const Vec2 c0{p0.x + span, p0.y};
            const Vec2 c1{p1.x - span, p1.y};
            constexpr int kSegs = 16;
            Vec2 prev = p0;
            const Vec4 glow_col = (pulse > 0.02f) ? renderer::ui_tint(col, Vec4{1.0f, 0.94f, 0.38f, 1.0f}, pulse * 0.85f) : col;
            const f32 eff_t = thick + pulse * 2.2f * sc;
            for (int s = 1; s <= kSegs; ++s) {
                const f32 t = static_cast<f32>(s) / static_cast<f32>(kSegs);
                const f32 u = 1.0f - t;
                const Vec2 pt{
                    u * u * u * p0.x + 3.0f * u * u * t * c0.x + 3.0f * u * t * t * c1.x + t * t * t * p1.x,
                    u * u * u * p0.y + 3.0f * u * u * t * c0.y + 3.0f * u * t * t * c1.y + t * t * t * p1.y,
                };
                const Vec4 seg_col = col_end ? renderer::ui_tint(glow_col, *col_end, t) : glow_col;
                if (pulse > 0.08f) {
                    ui.line(prev.x, prev.y, pt.x, pt.y, eff_t + 3.2f * sc, renderer::ui_alpha(seg_col, pulse * 0.28f));
                }
                ui.line(prev.x, prev.y, pt.x, pt.y, eff_t, seg_col);
                prev = pt;
            }
        };

        // =====================================================================
        // TOP BAR: 7 RESPONSIVE STUDIO TABS + LOAD / SAVE + LIVE PLAY [F5]
        // (Content-fitted widths + automatic 2-row wrap in narrow Split View -> zero overlap ever!)
        // =====================================================================
        static constexpr int kPawnTabCount = 7;
        const char* tab_names_full[kPawnTabCount]  = {"Blueprint", "Character", "Camera & Move", "Audio", "Anim Graph", "Controls", "Smart Retarget"};
        const char* tab_names_short[kPawnTabCount] = {"Blueprint", "Char", "Camera", "Audio", "Anim", "Pad", "Retarget"};
        const Vec4  tab_cols[kPawnTabCount]        = {col_accent, col_green, col_accent, col_amber, col_cyan, col_violet, col_cyan};

        const f32 gap_x   = 4.0f * sc;
        const f32 pad_bar = 6.0f * sc;
        const f32 tab_fs  = 11.6f * sc;
        const f32 act_fs  = 11.4f * sc;
        const f32 play_w  = std::max(88.0f * sc, ui.measure_text("> PLAY [F5]", act_fs) + 18.0f * sc);
        const f32 save_w  = std::max(50.0f * sc, ui.measure_text("Save", act_fs) + 18.0f * sc);
        const f32 load_w  = std::max(50.0f * sc, ui.measure_text("Load", act_fs) + 18.0f * sc);
        const f32 acts_w  = load_w + save_w + play_w + gap_x * 2.0f;

        auto measure_tabs = [&](const char* const names[kPawnTabCount], f32 pad_each, f32 out_w[kPawnTabCount]) -> f32 {
            f32 sum = 0.0f;
            for (int ti = 0; ti < kPawnTabCount; ++ti) {
                out_w[ti] = ui.measure_text(names[ti], tab_fs) + pad_each;
                sum += out_w[ti];
            }
            return sum + gap_x * static_cast<f32>(kPawnTabCount - 1);
        };

        f32 tab_ws[kPawnTabCount]{};
        const char* const* use_names = tab_names_full;
        f32 tabs_total_w = measure_tabs(tab_names_full, 20.0f * sc, tab_ws);
        const f32 inner_w = std::max(120.0f * sc, cw - pad_bar * 2.0f);
        const f32 min_mid_gap = 10.0f * sc;

        // Step 1: If full labels don't fit on 1 row with actions, try compact labels first (zero ellipsis)
        if (tabs_total_w + min_mid_gap + acts_w > inner_w) {
            use_names = tab_names_short;
            tabs_total_w = measure_tabs(tab_names_short, 16.0f * sc, tab_ws);
        }

        // Step 2: If even compact labels + actions don't fit on 1 row, wrap cleanly onto 2 rows
        const bool two_row_bar = (tabs_total_w + min_mid_gap + acts_w > inner_w);
        const f32 bar_row_h = 30.0f * sc;
        const f32 bar_h = two_row_bar ? (bar_row_h * 2.0f + 12.0f * sc) : (bar_row_h + 8.0f * sc);
        ui.rect_rounded(cx, cy, cw, bar_h, 7.0f * sc, col_bg, col_border, 1.0f * sc);

        // If 2-row mode and tabs alone still exceed inner_w, scale tab widths proportionally to fit inner_w
        if (two_row_bar) {
            // Re-try full labels when tabs get the whole first row to themselves!
            f32 full_ws[kPawnTabCount]{};
            const f32 full_total = measure_tabs(tab_names_full, 18.0f * sc, full_ws);
            if (full_total <= inner_w) {
                use_names = tab_names_full;
                for (int ti = 0; ti < kPawnTabCount; ++ti) tab_ws[ti] = full_ws[ti];
                tabs_total_w = full_total;
            }
            const f32 avail_tabs = std::max(100.0f * sc, inner_w - gap_x * static_cast<f32>(kPawnTabCount - 1));
            const f32 raw_sum = tabs_total_w - gap_x * static_cast<f32>(kPawnTabCount - 1);
            if (raw_sum > avail_tabs && raw_sum > 1.0f) {
                const f32 k = avail_tabs / raw_sum;
                for (int ti = 0; ti < kPawnTabCount; ++ti) tab_ws[ti] *= k;
            }
        }

        f32 tx = cx + pad_bar;
        const f32 tab_y = cy + 4.0f * sc;
        const f32 act_y = two_row_bar ? (tab_y + bar_row_h + 4.0f * sc) : tab_y;
        const f32 tab_h = bar_row_h;

        for (int ti = 0; ti < kPawnTabCount; ++ti) {
            const bool active_t = (pawn_ui_.active_tab == ti);
            if (pill_btn(tx, tab_y, tab_ws[ti], tab_h, use_names[ti], active_t, tab_cols[ti], 11.6f)) {
                pawn_ui_.active_tab = ti;
            }
            if (active_t) {
                const f32 ind_pad = std::min(8.0f * sc, tab_ws[ti] * 0.2f);
                ui.rect_rounded(tx + ind_pad, tab_y + tab_h - 2.5f * sc,
                                std::max(8.0f * sc, tab_ws[ti] - ind_pad * 2.0f),
                                2.5f * sc, 1.5f * sc, tab_cols[ti]);
            }
            tx += tab_ws[ti] + gap_x;
        }

        // Right-aligned quick actions: Load, Save, PLAY / STOP [F5] (guaranteed non-overlapping!)
        f32 rx = cx + cw - pad_bar;
        rx -= play_w;
        if (editor_mode) {
            if (pill_btn(rx, act_y, play_w, tab_h, "> PLAY [F5]", true, col_green, 11.4f)) {
                if (win_pawn_studio_.docked && active_dock_tab_ >= 0) {
                    dock_split_mode_ = true;
                }
                enter_play_mode();
            }
        } else {
            if (pill_btn(rx, act_y, play_w, tab_h, "STOP [F5]", true, col_danger, 11.4f)) {
                stop_play_mode(world);
            }
        }
        rx -= save_w + gap_x;
        if (pill_btn(rx, act_y, save_w, tab_h, "Save", false, col_accent, 11.4f)) {
            const auto p = save_pawn_file_dialog();
            if (!p.empty()) {
                if (pawn_sys_.save_pawn_asset(p, asset_vfs_.root())) {
                    std::error_code rec;
                    const auto rel = std::filesystem::relative(p, asset_vfs_.root(), rec);
                    pawn_sys_.asset_path = (!rec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0)
                                               ? rel.generic_string() : p.generic_string();
                    scene_dirty = true;
                    watch_blueprint_file(p);
                    toast("Saved Pawn Blueprint -> " + p.filename().string());
                    asset_vfs_.request_rescan();
                } else {
                    toast("Failed to save .nova.pawn.json!");
                }
            }
        }
        rx -= load_w + gap_x;
        if (pill_btn(rx, act_y, load_w, tab_h, "Load", false, col_accent, 11.4f)) {
            const auto p = open_pawn_file_dialog();
            if (!p.empty()) {
                std::string err;
                if (pawn_sys_.load_pawn_asset(p, asset_vfs_.root(), &err)) {
                    std::error_code rec;
                    const auto rel = std::filesystem::relative(p, asset_vfs_.root(), rec);
                    pawn_sys_.asset_path = (!rec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0)
                                               ? rel.generic_string() : p.generic_string();
                    scene_dirty = true;
                    watch_blueprint_file(p);
                    sync_pawn_character_to_gpu(world);
                    toast("Loaded Pawn Blueprint -> " + pawn_sys_.pawn_name);
                } else {
                    toast("Load failed: " + err);
                }
            }
        }

        const f32 body_y = cy + bar_h + 6.0f * sc;
        const f32 body_h = std::max(260.0f * sc, ch - bar_h - 8.0f * sc);

        // =====================================================================
        // TAB 0: VISUAL PAWN BLUEPRINT NODE GRAPH (Collapsible Palette & Telemetry Drawers + Full-Height Canvas!)
        // =====================================================================
        if (pawn_ui_.active_tab == 0) {
            poll_blueprint_hot_reload();

            // ---- Problems: re-checked every frame, so they appear / disappear while you edit.
            const std::vector<gameplay::BpIssue> bp_issues = pawn_sys_.blueprint.validate();
            std::unordered_map<u32, const gameplay::BpIssue*> worst_issue; // node -> most severe issue
            int n_errors = 0, n_warnings = 0;
            for (const gameplay::BpIssue& is : bp_issues) {
                if (is.level == gameplay::BpIssueLevel::Error) ++n_errors;
                else if (is.level == gameplay::BpIssueLevel::Warning) ++n_warnings;
                if (is.node_id == 0) continue;
                auto it = worst_issue.find(is.node_id);
                if (it == worst_issue.end() || static_cast<int>(is.level) > static_cast<int>(it->second->level)) {
                    worst_issue[is.node_id] = &is;
                }
            }
            auto issue_color = [&](gameplay::BpIssueLevel lv) -> Vec4 {
                return lv == gameplay::BpIssueLevel::Error ? col_danger
                     : lv == gameplay::BpIssueLevel::Warning ? col_amber : col_accent;
            };

            // ---- Quick-Add menu geometry (blocks the canvas underneath while open)
            const f32 qa_w = 236.0f * sc;
            const f32 qa_h = 292.0f * sc;
            const bool over_quick = pawn_ui_.quick_open && hit(pawn_ui_.quick_screen.x, pawn_ui_.quick_screen.y, qa_w, qa_h);

            const bool show_l = pawn_ui_.show_palette && (cw >= 460.0f * sc);
            const bool show_r = (pawn_ui_.show_telemetry || pawn_ui_.selected_node != 0) && (cw >= 520.0f * sc);
            const f32 left_w  = show_l ? std::clamp(cw * 0.21f, 152.0f * sc, 200.0f * sc) : 0.0f;
            const f32 right_w = show_r ? std::clamp(cw * 0.23f, 180.0f * sc, 232.0f * sc) : 0.0f;
            const f32 mid_x   = cx + (show_l ? (left_w + 6.0f * sc) : 0.0f);
            const f32 mid_w   = std::max(200.0f * sc, cw - (show_l ? (left_w + 6.0f * sc) : 0.0f) - (show_r ? (right_w + 6.0f * sc) : 0.0f));
            const f32 right_x = mid_x + mid_w + 6.0f * sc;

            // ---- LEFT COLLAPSIBLE DRAWER: Presets + Add Node Palette ----
            if (show_l) {
            ui.rect_rounded(cx, body_y, left_w, body_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(cx + 2.0f * sc, body_y + 2.0f * sc, left_w - 4.0f * sc, body_h - 4.0f * sc);
            f32 ly = body_y + 7.0f * sc;
            const f32 lx = cx + 6.0f * sc;
            const f32 lw = left_w - 12.0f * sc;

            ui.text(lx, ly, "1-CLICK TEMPLATES", 10.0f * sc, renderer::kNovaStudioTheme.positive_text);
            ly += 15.0f * sc;
            for (u8 pi = 0; pi < static_cast<u8>(gameplay::PawnPresetTemplate::Count); ++pi) {
                const auto preset = static_cast<gameplay::PawnPresetTemplate>(pi);
                if (pill_btn(lx, ly, lw, 22.0f * sc, gameplay::to_string(preset), false,
                             pi == 0 ? col_accent : (pi == 1 ? col_accent : col_green), 9.8f)) {
                    // The TPS locomotion template needs its character + clips: load the pack first if missing.
                    if (preset == gameplay::PawnPresetTemplate::TpsSideLocomotion &&
                        !pawn_sys_.animator.has_turn_in_place_clips()) {
                        (void)load_tps_locomotion_pack(world);
                    }
                    pawn_sys_.apply_preset(preset);
                    pawn_ui_.selected_node = 0;
                    pawn_ui_.pan = {0.0f, 0.0f};
                    toast(std::string("Applied Pawn Preset -> ") + gameplay::to_string(preset));
                }
                ly += 24.0f * sc;
            }

            ly += 4.0f * sc;
            ui.rect(lx, ly, lw, 1.0f * sc, col_border);
            ly += 7.0f * sc;
            ui.text(lx, ly, "+ ADD BLUEPRINT NODE", 10.0f * sc, col_amber);
            ly += 15.0f * sc;

            // Category filter pills (2 rows of 4; "SFX" also lists Variables, "UI" = HUD panels)
            const char* cshort[7] = {"Event", "Flow", "Cam", "Move", "Anim", "SFX", "UI"};
            const int cat_ids[7] = {0, 1, 2, 3, 4, 5, 7};
            const f32 cbw = (lw - 9.0f * sc) / 4.0f;
            for (int pi_c = 0; pi_c < 7; ++pi_c) {
                const int ci = cat_ids[pi_c];
                const f32 bx = lx + static_cast<f32>(pi_c % 4) * (cbw + 3.0f * sc);
                const f32 by = ly + static_cast<f32>(pi_c / 4) * 21.0f * sc;
                if (pill_btn(bx, by, cbw, 19.0f * sc, cshort[pi_c], pawn_ui_.palette_cat == ci,
                             cat_color(static_cast<gameplay::BpNodeCategory>(ci)), 9.2f)) {
                    pawn_ui_.palette_cat = ci;
                }
            }
            ly += 44.0f * sc;

            const auto sel_cat = static_cast<gameplay::BpNodeCategory>(pawn_ui_.palette_cat);
            for (u8 k = 0; k < static_cast<u8>(gameplay::BpNodeKind::Count); ++k) {
                const auto kind = static_cast<gameplay::BpNodeKind>(k);
                const auto cat = gameplay::blueprint_node_category(kind);
                if (cat != sel_cat && !(sel_cat == gameplay::BpNodeCategory::AudioFx && cat == gameplay::BpNodeCategory::Variable)) {
                    continue;
                }
                if (ly + 22.0f * sc > body_y + body_h - 4.0f * sc) break;
                if (pill_btn(lx, ly, lw, 20.5f * sc, std::string("+ ") + gameplay::blueprint_node_title(kind),
                             false, cat_color(cat), 9.6f)) {
                    const Vec2 spawn_pos{
                        (mid_w * 0.35f) / std::max(pawn_ui_.zoom, 0.3f) - pawn_ui_.pan.x,
                        (body_h * 0.25f) / std::max(pawn_ui_.zoom, 0.3f) - pawn_ui_.pan.y,
                    };
                    pawn_ui_.selected_node = pawn_sys_.blueprint.add_node(kind, spawn_pos);
                }
                ly += 22.5f * sc;
            }
            ui.pop_clip();
            } // end if (show_l)

            // ---- CENTER PANEL: Interactive Blueprint Canvas ----
            const f32 log_h = 24.0f * sc;
            const f32 can_h = std::max(180.0f * sc, body_h - log_h - 4.0f * sc);
            ui.rect_rounded(mid_x, body_y, mid_w, can_h, 6.0f * sc, theme.well, col_border, 1.0f * sc);
            ui.push_clip(mid_x + 1.0f * sc, body_y + 1.0f * sc, mid_w - 2.0f * sc, can_h - 2.0f * sc);

            const bool can_hov = hit(mid_x, body_y, mid_w, can_h) && !over_quick;
            if (hit(mid_x, body_y, mid_w, can_h)) bp_canvas_hover_t_ = ui_time_sec_;
            // Right-mouse drag pans the Blueprint canvas smoothly!
            if (can_hov && rmb_d) {
                if (!pawn_ui_.panning) {
                    pawn_ui_.panning = true;
                    pawn_ui_.pan_anchor = {mx, my};
                } else {
                    pawn_ui_.pan.x += (mx - pawn_ui_.pan_anchor.x) / std::max(pawn_ui_.zoom, 0.3f);
                    pawn_ui_.pan.y += (my - pawn_ui_.pan_anchor.y) / std::max(pawn_ui_.zoom, 0.3f);
                    pawn_ui_.pan_anchor = {mx, my};
                }
            } else {
                pawn_ui_.panning = false;
            }
            if (can_hov && std::abs(input.wheel_delta()) > 1e-4f) {
                pawn_ui_.zoom = std::clamp(pawn_ui_.zoom + input.wheel_delta() * 0.08f, 0.55f, 1.45f);
            }

            const f32 z = pawn_ui_.zoom * sc;
            auto to_screen = [&](Vec2 gp) -> Vec2 {
                return {mid_x + (gp.x + pawn_ui_.pan.x) * z, body_y + (gp.y + pawn_ui_.pan.y) * z};
            };

            // Subtle Blueprint grid lines
            const f32 grid_step = 28.0f * z;
            if (grid_step >= 10.0f) {
                const f32 ox = std::fmod(pawn_ui_.pan.x * z, grid_step);
                const f32 oy = std::fmod(pawn_ui_.pan.y * z, grid_step);
                const Vec4 gcol = renderer::ui_alpha(theme.border, 0.45f);
                for (f32 gx = mid_x + ox; gx < mid_x + mid_w; gx += grid_step) {
                    ui.line(gx, body_y, gx, body_y + can_h, 1.0f, gcol);
                }
                for (f32 gy = body_y + oy; gy < body_y + can_h; gy += grid_step) {
                    ui.line(mid_x, gy, mid_x + mid_w, gy, 1.0f, gcol);
                }
            }

            // Helper to compute exact pin screen coordinates for any node
            const f32 node_w_base = 178.0f;
            const f32 hdr_h_base = 24.0f;
            const f32 row_h_base = 18.0f;
            auto node_height_base = [&](const gameplay::BpNode& n) -> f32 {
                const usize rows = std::max<usize>(1u, std::max(n.inputs.size(), n.outputs.size()));
                return hdr_h_base + static_cast<f32>(rows) * row_h_base + 10.0f;
            };
            auto pin_screen_pos = [&](const gameplay::BpNode& n, bool is_out, i32 pin_idx) -> Vec2 {
                const Vec2 tl = to_screen(n.pos);
                const f32 px = is_out ? (tl.x + (node_w_base - 8.0f) * z) : (tl.x + 8.0f * z);
                const f32 py = tl.y + (hdr_h_base + 10.0f + static_cast<f32>(pin_idx) * row_h_base) * z;
                return {px, py};
            };

            // Draw all connected wires first (underneath nodes)
            for (const gameplay::BpWire& w : pawn_sys_.blueprint.wires()) {
                const auto* fn = pawn_sys_.blueprint.find_node(w.from_node);
                const auto* tn = pawn_sys_.blueprint.find_node(w.to_node);
                if (!fn || !tn) continue;
                if (w.from_pin < 0 || static_cast<usize>(w.from_pin) >= fn->outputs.size()) continue;
                if (w.to_pin < 0 || static_cast<usize>(w.to_pin) >= tn->inputs.size()) continue;
                const Vec2 p0 = pin_screen_pos(*fn, true, w.from_pin);
                const Vec2 p1 = pin_screen_pos(*tn, false, w.to_pin);
                const gameplay::BpPinType wft = fn->outputs[static_cast<usize>(w.from_pin)].type;
                const gameplay::BpPinType wtt = tn->inputs[static_cast<usize>(w.to_pin)].type;
                const Vec4 wc = pin_color(wft);
                const Vec4 wc_end = pin_color(wtt);
                draw_bezier_wire(p0, p1, wc, 2.0f * sc, w.exec_pulse,
                                 gameplay::bp_pin_converts(wft, wtt) ? &wc_end : nullptr);
            }

            // Draw live wire being dragged by the user!
            if (pawn_ui_.wiring_from_node != 0) {
                if (const auto* fn = pawn_sys_.blueprint.find_node(pawn_ui_.wiring_from_node)) {
                    if (pawn_ui_.wiring_from_pin >= 0 &&
                        static_cast<usize>(pawn_ui_.wiring_from_pin) < fn->outputs.size()) {
                        const Vec2 p0 = pin_screen_pos(*fn, true, pawn_ui_.wiring_from_pin);
                        const Vec4 wc = pin_color(fn->outputs[static_cast<usize>(pawn_ui_.wiring_from_pin)].type);
                        draw_bezier_wire(p0, {mx, my}, wc, 2.4f * sc, 0.7f);
                    }
                }
            }

            // Draw Blueprint Nodes
            u32 node_to_delete = 0;
            bool clicked_any_node_or_pin = false;
            bool mouse_over_node = false;
            for (gameplay::BpNode& n : pawn_sys_.blueprint.nodes()) {
                const Vec2 tl = to_screen(n.pos);
                const f32 nw = node_w_base * z;
                const f32 nh = node_height_base(n) * z;
                const f32 hh = hdr_h_base * z;
                const bool is_sel = (pawn_ui_.selected_node == n.id);
                const Vec4 hc = cat_color(gameplay::blueprint_node_category(n.kind));

                // Subtle live pulse glow border when node executes!
                if (n.exec_pulse > 0.05f) {
                    ui.rect_rounded(tl.x - 3.0f * sc, tl.y - 3.0f * sc, nw + 6.0f * sc, nh + 6.0f * sc,
                                    8.0f * sc, renderer::ui_alpha(Vec4{1.0f, 0.90f, 0.32f, 1.0f}, n.exec_pulse * 0.35f));
                }
                const auto wi = worst_issue.find(n.id);
                const gameplay::BpIssue* n_issue = (wi != worst_issue.end()) ? wi->second : nullptr;
                const bool n_err = n_issue && n_issue->level == gameplay::BpIssueLevel::Error;
                const Vec4 bdr = is_sel ? col_accent
                               : (n_err ? col_danger : renderer::ui_alpha(hc, 0.65f));
                if (can_hov && hit(tl.x, tl.y, nw, nh)) mouse_over_node = true;
                ui.rect_rounded(tl.x, tl.y, nw, nh, 6.0f * sc, theme.card, bdr,
                                (is_sel ? 1.8f : 1.1f) * sc);
                ui.rect_rounded(tl.x, tl.y, nw, hh, 5.0f * sc, renderer::ui_alpha(hc, 0.85f));

                const std::string& hdr_lbl = n.custom_title.empty() ? std::string(gameplay::blueprint_node_title(n.kind))
                                                                    : n.custom_title;
                ui.text(tl.x + 7.0f * z, tl.y + 5.0f * z,
                        renderer::ui_fit_label(ui, hdr_lbl, 10.2f * z, nw - 24.0f * z),
                        10.2f * z, Vec4{0.98f, 0.99f, 1.0f, 1.0f});

                // Problem badge: red = error, amber = warning, blue = tip. Hover to read, select node to Fix.
                if (n_issue) {
                    const f32 bx_c = tl.x + nw - 28.0f * z;
                    const f32 by_c = tl.y + hh * 0.5f;
                    const f32 br = 6.5f * z;
                    ui.circle_filled(bx_c, by_c, br, issue_color(n_issue->level), 16);
                    const f32 ew = ui.measure_text("!", 9.5f * z);
                    ui.text(bx_c - ew * 0.5f, by_c - 5.0f * z, "!", 9.5f * z, Vec4{0.05f, 0.05f, 0.07f, 1.0f});
                    if (can_hov && std::hypot(mx - bx_c, my - by_c) <= br + 2.0f * sc) uictx.set_tooltip(n_issue->message);
                }

                // Tiny [x] delete node button on header right
                const f32 dx = tl.x + nw - 16.0f * z;
                const f32 dy = tl.y + 3.0f * z;
                const bool del_hov = can_hov && hit(dx, dy, 13.0f * z, 16.0f * z);
                ui.text(dx + 3.0f * z, dy + 2.0f * z, "x", 10.0f * z, del_hov ? col_danger : renderer::ui_alpha(renderer::kNovaStudioTheme.text, 0.72f));
                if (del_hov && lmb_p) {
                    node_to_delete = n.id;
                    clicked_any_node_or_pin = true;
                }

                // Header drag to reposition node
                if (can_hov && !del_hov && hit(tl.x, tl.y, nw, hh) && lmb_p) {
                    pawn_ui_.selected_node = n.id;
                    pawn_ui_.dragging_node = n.id;
                    pawn_ui_.drag_offset = {mx - tl.x, my - tl.y};
                    clicked_any_node_or_pin = true;
                } else if (can_hov && hit(tl.x, tl.y, nw, nh) && lmb_p) {
                    pawn_ui_.selected_node = n.id;
                    clicked_any_node_or_pin = true;
                }

                // Input pins (left edge)
                for (i32 pi = 0; pi < static_cast<i32>(n.inputs.size()); ++pi) {
                    const Vec2 pp = pin_screen_pos(n, false, pi);
                    const Vec4 pc = pin_color(n.inputs[static_cast<usize>(pi)].type);
                    const bool valid_target = pawn_ui_.wiring_from_node != 0 &&
                                              pawn_sys_.blueprint.can_connect(pawn_ui_.wiring_from_node,
                                                                              pawn_ui_.wiring_from_pin, n.id, pi);
                    const bool phov = can_hov && std::hypot(mx - pp.x, my - pp.y) <= 9.5f * z;
                    const f32 pr = (valid_target || phov ? 5.2f : 4.0f) * z;
                    ui.circle_filled(pp.x, pp.y, pr, pc, 12);
                    if (phov && pawn_ui_.wiring_from_node != 0 && !valid_target) {
                        // Refused: red ring + the reason, instead of silently ignoring the drop.
                        ui.circle_outline(pp.x, pp.y, 8.0f * z, 1.6f * sc, col_danger, 16);
                        uictx.set_tooltip("Can't connect: " + pawn_sys_.blueprint.why_cannot_connect(
                            pawn_ui_.wiring_from_node, pawn_ui_.wiring_from_pin, n.id, pi));
                    } else if (phov && pawn_ui_.wiring_from_node != 0) {
                        if (const auto* wfn = pawn_sys_.blueprint.find_node(pawn_ui_.wiring_from_node)) {
                            const auto ft = wfn->outputs[static_cast<usize>(pawn_ui_.wiring_from_pin)].type;
                            const auto tt = n.inputs[static_cast<usize>(pi)].type;
                            if (gameplay::bp_pin_converts(ft, tt)) {
                                uictx.set_tooltip(ft == gameplay::BpPinType::Bool
                                    ? "Converts Bool to Float: true = 1, false = 0"
                                    : "Converts Float to Bool: any non-zero value = true");
                            }
                        }
                    }
                    ui.text(pp.x + 8.0f * z, pp.y - 5.5f * z, n.inputs[static_cast<usize>(pi)].name, 9.2f * z, col_text);
                    if (phov && lmb_r && valid_target) {
                        pawn_sys_.blueprint.connect(pawn_ui_.wiring_from_node, pawn_ui_.wiring_from_pin, n.id, pi);
                        pawn_ui_.wiring_from_node = 0;
                    } else if (phov && input.was_pressed(platform::MouseButton::Right)) {
                        pawn_sys_.blueprint.disconnect_pin(n.id, false, pi);
                    }
                }

                // Output pins (right edge)
                for (i32 pi = 0; pi < static_cast<i32>(n.outputs.size()); ++pi) {
                    const Vec2 pp = pin_screen_pos(n, true, pi);
                    const Vec4 pc = pin_color(n.outputs[static_cast<usize>(pi)].type);
                    const bool phov = can_hov && std::hypot(mx - pp.x, my - pp.y) <= 9.5f * z;
                    ui.circle_filled(pp.x, pp.y, (phov ? 5.2f : 4.0f) * z, pc, 12);
                    const std::string& lbl = n.outputs[static_cast<usize>(pi)].name;
                    const f32 lw_t = ui.measure_text(lbl, 9.2f * z);
                    ui.text(pp.x - 8.0f * z - lw_t, pp.y - 5.5f * z, lbl, 9.2f * z, col_text);
                    if (phov && lmb_p) {
                        pawn_ui_.wiring_from_node = n.id;
                        pawn_ui_.wiring_from_pin = pi;
                        pawn_ui_.dragging_node = 0;
                        clicked_any_node_or_pin = true;
                    } else if (phov && input.was_pressed(platform::MouseButton::Right)) {
                        pawn_sys_.blueprint.disconnect_pin(n.id, true, pi);
                    }
                }
            }

            if (pawn_ui_.selected_node != pawn_ui_.last_selected_node) {
                if (focused_text_id == 9610u) focused_text_id = 0; // name field belongs to the old node
                pawn_ui_.last_selected_node = pawn_ui_.selected_node;
            }
            if (node_to_delete != 0) {
                pawn_sys_.blueprint.remove_node(node_to_delete);
                if (pawn_ui_.selected_node == node_to_delete) pawn_ui_.selected_node = 0;
            }
            if (pawn_ui_.dragging_node != 0) {
                if (lmb_d) {
                    if (auto* dn = pawn_sys_.blueprint.find_node(pawn_ui_.dragging_node)) {
                        dn->pos.x = (mx - pawn_ui_.drag_offset.x - mid_x) / z - pawn_ui_.pan.x;
                        dn->pos.y = (my - pawn_ui_.drag_offset.y - body_y) / z - pawn_ui_.pan.y;
                    }
                } else {
                    pawn_ui_.dragging_node = 0;
                }
            }
            if (lmb_r && pawn_ui_.wiring_from_node != 0) {
                // Dropped into empty canvas: open Quick-Add with only the nodes that accept this wire.
                if (can_hov && !mouse_over_node) {
                    pawn_ui_.quick_open = true;
                    pawn_ui_.quick_from_node = pawn_ui_.wiring_from_node;
                    pawn_ui_.quick_from_pin = pawn_ui_.wiring_from_pin;
                    pawn_ui_.quick_graph = {(mx - mid_x) / z - pawn_ui_.pan.x + 12.0f, (my - body_y) / z - pawn_ui_.pan.y - 30.0f};
                    pawn_ui_.quick_screen = {std::clamp(mx + 8.0f * sc, mid_x + 4.0f * sc, std::max(mid_x + 4.0f * sc, mid_x + mid_w - qa_w - 4.0f * sc)),
                                             std::clamp(my - 20.0f * sc, body_y + 4.0f * sc, std::max(body_y + 4.0f * sc, body_y + can_h - qa_h - 4.0f * sc))};
                    pawn_ui_.quick_filter.clear();
                    pawn_ui_.quick_scroll = 0.0f;
                    focused_text_id = 9601u; // type right away to filter
                }
                pawn_ui_.wiring_from_node = 0;
            }
            if (can_hov && lmb_p && !clicked_any_node_or_pin) {
                pawn_ui_.selected_node = 0;
                if (pawn_ui_.quick_open) close_quick_add();
            }
            // Delete key removes the selected node (when not typing).
            if (can_hov && focused_text_id == 0 && pawn_ui_.selected_node != 0 &&
                input.was_pressed(platform::Key::Delete)) {
                pawn_sys_.blueprint.remove_node(pawn_ui_.selected_node);
                pawn_ui_.selected_node = 0;
            }

            // Floating compact drawer toggles + Auto-Fit right inside Blueprint Canvas top corners!
            {
                const f32 fy = body_y + 6.0f * sc;
                const f32 fh = 20.0f * sc;
                if (pill_btn(mid_x + 6.0f * sc, fy, 68.0f * sc, fh, pawn_ui_.show_palette ? "< Palette" : "Palette >",
                             pawn_ui_.show_palette, col_amber, 9.2f)) {
                    pawn_ui_.show_palette = !pawn_ui_.show_palette;
                }
                const f32 det_w = 78.0f * sc;
                const f32 fit_w = 42.0f * sc;
                if (pill_btn(mid_x + mid_w - det_w - 6.0f * sc, fy, det_w, fh,
                             show_r ? "Details >" : "< Details", show_r, col_accent, 9.2f)) {
                    pawn_ui_.show_telemetry = !show_r;
                    if (!pawn_ui_.show_telemetry) pawn_ui_.selected_node = 0;
                }
                if (pill_btn(mid_x + mid_w - det_w - fit_w - 10.0f * sc, fy, fit_w, fh, "Fit", false, col_green, 9.2f)) {
                    // Auto-Fit all Blueprint nodes cleanly inside the visible canvas!
                    if (!pawn_sys_.blueprint.nodes().empty()) {
                        f32 min_x = 1e9f, min_y = 1e9f, max_x = -1e9f, max_y = -1e9f;
                        for (const auto& nd : pawn_sys_.blueprint.nodes()) {
                            min_x = std::min(min_x, nd.pos.x);
                            min_y = std::min(min_y, nd.pos.y);
                            max_x = std::max(max_x, nd.pos.x + 175.0f);
                            max_y = std::max(max_y, nd.pos.y + 82.0f);
                        }
                        const f32 bw = std::max(120.0f, max_x - min_x);
                        const f32 bh = std::max(100.0f, max_y - min_y);
                        pawn_ui_.zoom = std::clamp(std::min((mid_w - 40.0f * sc) / (bw * sc), (can_h - 56.0f * sc) / (bh * sc)), 0.55f, 1.25f);
                        pawn_ui_.pan.x = -min_x + 20.0f;
                        pawn_ui_.pan.y = -min_y + 34.0f;
                    }
                }
            }

            // Canvas overlay hint
            ui.text(mid_x + 8.0f * sc, body_y + can_h - 16.0f * sc,
                    "Drag a pin to wire  |  Drop in empty space: add a connected node  |  RMB drag: pan  |  RMB pin: unwire  |  Del: delete",
                    9.4f * sc, renderer::ui_alpha(col_muted, 0.80f));
            ui.pop_clip();

            // ---- QUICK-ADD MENU (opened by dropping a wire into empty space)
            if (pawn_ui_.quick_open) {
                const auto* qfn = pawn_sys_.blueprint.find_node(pawn_ui_.quick_from_node);
                if (!qfn || pawn_ui_.quick_from_pin < 0 || static_cast<usize>(pawn_ui_.quick_from_pin) >= qfn->outputs.size()) {
                    close_quick_add();
                } else {
                    const gameplay::BpPinType qt = qfn->outputs[static_cast<usize>(pawn_ui_.quick_from_pin)].type;
                    const f32 qx = pawn_ui_.quick_screen.x, qy = pawn_ui_.quick_screen.y;
                    ui.rect_rounded(qx, qy, qa_w, qa_h, 7.0f * sc, renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.99f), pin_color(qt), 1.2f * sc);
                    ui.text(qx + 9.0f * sc, qy + 7.0f * sc,
                            std::format("Add node for this {} wire", gameplay::to_string(qt)), 10.0f * sc, col_muted);
                    bool picked_first = false;
                    if (input.was_pressed(platform::Key::Escape) && pawn_ui_.quick_filter.empty()) {
                        close_quick_add();
                    } else {
                        bool committed = false;
                        (void)uictx.text_input_box(9601u, qx + 7.0f * sc, qy + 23.0f * sc, qa_w - 14.0f * sc, 24.0f * sc,
                                                   pawn_ui_.quick_filter, "Search nodes...", input, focused_text_id, true,
                                                   &committed, ui_time_sec_);
                        picked_first = committed;
                    }
                    if (pawn_ui_.quick_open) {
                        // Filter: every word must be in the title or category.
                        std::string q;
                        for (unsigned char c : pawn_ui_.quick_filter) q.push_back(static_cast<char>(std::tolower(c)));
                        std::vector<gameplay::BpNodeMatch> list;
                        for (const gameplay::BpNodeMatch& m : gameplay::PawnBlueprintGraph::nodes_accepting(qt)) {
                            const std::string hay = std::string(gameplay::blueprint_node_title(m.kind)) + " " +
                                                    gameplay::to_string(gameplay::blueprint_node_category(m.kind));
                            if (renderer::UiCtx::query_matches(q, hay)) list.push_back(m);
                        }
                        const f32 list_y = qy + 53.0f * sc;
                        const f32 list_h = qa_h - 58.0f * sc;
                        const f32 row_h = 21.0f * sc;
                        const f32 max_scroll = std::max(0.0f, static_cast<f32>(list.size()) * row_h - list_h);
                        if (over_quick && std::abs(input.wheel_delta()) > 1e-4f) pawn_ui_.quick_scroll -= input.wheel_delta() * 40.0f * sc;
                        pawn_ui_.quick_scroll = std::clamp(pawn_ui_.quick_scroll, 0.0f, max_scroll);
                        int pick = (picked_first && !list.empty()) ? 0 : -1;
                        ui.push_clip(qx + 2.0f * sc, list_y, qa_w - 4.0f * sc, list_h);
                        for (usize i = 0; i < list.size(); ++i) {
                            const f32 ry2 = list_y + static_cast<f32>(i) * row_h - pawn_ui_.quick_scroll;
                            if (ry2 + row_h < list_y || ry2 > list_y + list_h) continue;
                            const auto& m = list[i];
                            const bool rh = hit(qx + 4.0f * sc, ry2, qa_w - 8.0f * sc, row_h - 1.0f * sc) &&
                                            my >= list_y && my <= list_y + list_h;
                            const Vec4 cc = cat_color(gameplay::blueprint_node_category(m.kind));
                            if (rh) ui.rect_rounded(qx + 4.0f * sc, ry2, qa_w - 8.0f * sc, row_h - 1.0f * sc, 4.0f * sc, col_hover);
                            ui.rect_rounded(qx + 8.0f * sc, ry2 + 5.0f * sc, 3.0f * sc, row_h - 11.0f * sc, 1.5f * sc, cc);
                            ui.text(qx + 17.0f * sc, uictx.text_y(ry2, row_h, 10.2f * sc), gameplay::blueprint_node_title(m.kind),
                                    10.2f * sc, rh ? col_text : Vec4{0.86f, 0.88f, 0.93f, 1.0f});
                            if (m.converts) {
                                const char* tag = qt == gameplay::BpPinType::Bool ? "Bool>Float" : "Float>Bool";
                                const f32 tw2 = ui.measure_text(tag, 8.6f * sc);
                                ui.text(qx + qa_w - tw2 - 12.0f * sc, uictx.text_y(ry2, row_h, 8.6f * sc), tag, 8.6f * sc, col_muted);
                            }
                            if (rh) uictx.set_tooltip(gameplay::blueprint_node_subtitle(m.kind));
                            if (rh && lmb_p) pick = static_cast<int>(i);
                        }
                        if (list.empty()) {
                            ui.text(qx + 10.0f * sc, list_y + 6.0f * sc, "No node takes this wire with that name", 9.8f * sc, col_muted);
                        }
                        ui.pop_clip();
                        if (pick >= 0) {
                            const auto& m = list[static_cast<usize>(pick)];
                            const u32 nid = pawn_sys_.blueprint.add_node(m.kind, pawn_ui_.quick_graph);
                            pawn_sys_.blueprint.connect(pawn_ui_.quick_from_node, pawn_ui_.quick_from_pin, nid, m.pin);
                            pawn_ui_.selected_node = nid;
                            close_quick_add();
                        } else if (lmb_p && !over_quick) {
                            close_quick_add(); // clicked elsewhere
                        }
                    }
                }
            }

            // Live Blueprint Debug Log Strip
            const f32 log_y = body_y + can_h + 4.0f * sc;
            ui.rect_rounded(mid_x, log_y, mid_w, log_h, 4.0f * sc, col_bg, col_border, 1.0f * sc);
            // Problems pill (right): click to jump to the next problem node.
            f32 log_text_w = mid_w - 16.0f * sc;
            {
                const int n_real = n_errors + n_warnings;
                const std::string plbl = n_real == 0 ? std::string("No problems")
                                       : std::format("{} problem{}", n_real, n_real == 1 ? "" : "s");
                const Vec4 pcol = n_errors > 0 ? col_danger : (n_warnings > 0 ? col_amber : col_green);
                const f32 pw = ui.measure_text(plbl, 9.8f * sc) + 22.0f * sc;
                const f32 px = mid_x + mid_w - pw - 3.0f * sc;
                if (pill_btn(px, log_y + 2.0f * sc, pw, log_h - 4.0f * sc, plbl, n_real > 0, pcol, 9.8f) && n_real > 0) {
                    std::vector<const gameplay::BpIssue*> real;
                    for (const auto& is : bp_issues) {
                        if (is.level != gameplay::BpIssueLevel::Info && is.node_id != 0) real.push_back(&is);
                    }
                    if (!real.empty()) {
                        pawn_ui_.problem_cursor = (pawn_ui_.problem_cursor + 1) % static_cast<int>(real.size());
                        const gameplay::BpIssue& is = *real[static_cast<usize>(pawn_ui_.problem_cursor)];
                        if (const auto* pn = pawn_sys_.blueprint.find_node(is.node_id)) {
                            pawn_ui_.selected_node = pn->id;
                            pawn_ui_.pan = {-pn->pos.x + (mid_w * 0.35f) / z, -pn->pos.y + (can_h * 0.35f) / z};
                        }
                    }
                }
                if (hit(px, log_y, pw, log_h) && n_real > 0) uictx.set_tooltip("Click to jump to the next problem");
                log_text_w = px - mid_x - 12.0f * sc;
            }
            const std::string last_msg = pawn_sys_.blueprint.debug_log().empty()
                                             ? "Blueprint VM Ready — Press [F5] Play or click Test Event"
                                             : ("LOG: " + pawn_sys_.blueprint.debug_log().back());
            ui.text(mid_x + 8.0f * sc, uictx.text_y(log_y, log_h, 10.0f * sc),
                    renderer::ui_fit_label(ui, last_msg, 10.0f * sc, std::max(20.0f * sc, log_text_w)),
                    10.0f * sc, pawn_sys_.blueprint.debug_log().empty() ? col_muted : col_green);

            // ---- RIGHT COLLAPSIBLE DRAWER: Selected Node Inspector + VM Controls ----
            std::optional<gameplay::BpIssue> pending_fix;
            if (show_r) {
            ui.rect_rounded(right_x, body_y, right_w, body_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(right_x + 2.0f * sc, body_y + 2.0f * sc, right_w - 4.0f * sc, body_h - 4.0f * sc);
            f32 ry = body_y + 8.0f * sc;
            const f32 rx_in = right_x + 7.0f * sc;
            const f32 rw_in = right_w - 14.0f * sc;

            if (pill_btn(rx_in, ry, rw_in, 23.0f * sc,
                         pawn_sys_.blueprint.enabled ? "BLUEPRINT VM: ACTIVE" : "BLUEPRINT VM: PAUSED",
                         pawn_sys_.blueprint.enabled, col_green, 10.2f)) {
                pawn_sys_.blueprint.enabled = !pawn_sys_.blueprint.enabled;
            }
            ry += 28.0f * sc;

            if (auto* sn = pawn_sys_.blueprint.find_node(pawn_ui_.selected_node)) {
                const Vec4 hc = cat_color(gameplay::blueprint_node_category(sn->kind));
                ui.text(rx_in, ry, gameplay::blueprint_node_title(sn->kind), 11.4f * sc, hc);
                ry += 16.0f * sc;
                const char* sub = gameplay::blueprint_node_subtitle(sn->kind);
                if (sub[0] != '\0') {
                    ui.text(rx_in, ry, renderer::ui_fit_label(ui, sub, 9.5f * sc, rw_in), 9.5f * sc, col_muted);
                    ry += 16.0f * sc;
                }
                ui.rect(rx_in, ry, rw_in, 1.0f * sc, col_border);
                ry += 8.0f * sc;

                // Problems on this node, in plain language, with a one-click Fix where one exists.
                for (const gameplay::BpIssue& is : bp_issues) {
                    if (is.node_id != sn->id) continue;
                    const Vec4 ic = issue_color(is.level);
                    // word-wrap into lines that fit the drawer
                    std::vector<std::string> lines;
                    {
                        const f32 fs_w = 9.6f * sc;
                        const f32 maxw = rw_in - 16.0f * sc;
                        std::string cur;
                        usize i0 = 0;
                        const std::string& msg = is.message;
                        while (i0 <= msg.size()) {
                            usize sp = msg.find(' ', i0);
                            if (sp == std::string::npos) sp = msg.size();
                            const std::string word = msg.substr(i0, sp - i0);
                            const std::string trial = cur.empty() ? word : cur + " " + word;
                            if (!cur.empty() && ui.measure_text(trial, fs_w) > maxw) { lines.push_back(cur); cur = word; }
                            else cur = trial;
                            i0 = sp + 1;
                        }
                        if (!cur.empty()) lines.push_back(cur);
                    }
                    const f32 box_h = 8.0f * sc + static_cast<f32>(lines.size()) * 13.0f * sc;
                    ui.rect_rounded(rx_in, ry, rw_in, box_h, 5.0f * sc, renderer::ui_tint(col_bg, ic, 0.14f),
                                    renderer::ui_alpha(ic, 0.6f), 1.0f * sc);
                    ui.rect_rounded(rx_in, ry + 4.0f * sc, 3.0f * sc, box_h - 8.0f * sc, 1.5f * sc, ic);
                    f32 ly2 = ry + 4.0f * sc;
                    for (const std::string& ln : lines) {
                        ui.text(rx_in + 9.0f * sc, ly2, ln, 9.6f * sc, col_text);
                        ly2 += 13.0f * sc;
                    }
                    ry += box_h + 4.0f * sc;
                    if (is.fix != gameplay::BpIssueFix::None) {
                        const char* fl = is.fix == gameplay::BpIssueFix::DeleteNode ? "Fix: delete this node" : "Fix: remove the wire";
                        if (pill_btn(rx_in, ry, rw_in, 21.0f * sc, fl, true, ic, 9.8f)) pending_fix = is; // applied after the drawer
                        ry += 25.0f * sc;
                    }
                }

                // Name field for nodes that refer to something by name (variable, HUD panel, command, ...)
                {
                    const char* name_lbl = nullptr;
                    std::string link_hint;
                    switch (sn->kind) {
                    case gameplay::BpNodeKind::VarSetBool: case gameplay::BpNodeKind::VarGetBool:
                    case gameplay::BpNodeKind::VarSetFloat: case gameplay::BpNodeKind::VarGetFloat:
                        name_lbl = "Variable name";
                        link_hint = "HUD: data-nova-text=\"bp." + sn->param_str + "\"";
                        break;
                    case gameplay::BpNodeKind::UiShowPanel: case gameplay::BpNodeKind::UiHidePanel:
                        name_lbl = "Panel name";
                        link_hint = "hud.html: data-nova-panel=\"" + sn->param_str + "\"";
                        break;
                    case gameplay::BpNodeKind::EventOnUiCommand:
                        name_lbl = "Command name";
                        link_hint = "html button: data-nova-cmd=\"bp:" + sn->param_str + "\"";
                        break;
                    case gameplay::BpNodeKind::SendSignal:
                        name_lbl = "Signal name";
                        link_hint = "Actor rule: When On Signal, Tag \"" + sn->param_str + "\"";
                        break;
                    case gameplay::BpNodeKind::EventOnSignal:
                        name_lbl = "Signal name";
                        link_hint = "Actor rule: Emit Signal \"" + sn->param_str + "\" -> Target Player";
                        break;
                    case gameplay::BpNodeKind::AnimCrossfadeState: name_lbl = "State name"; break;
                    case gameplay::BpNodeKind::DebugPrintLog:      name_lbl = "Message"; break;
                    case gameplay::BpNodeKind::AudioPlayCustomWav: name_lbl = "WAV file"; break;
                    default: break;
                    }
                    if (name_lbl) {
                        ui.text(rx_in, ry, name_lbl, 10.0f * sc, col_muted);
                        ry += 14.0f * sc;
                        (void)uictx.text_input_box(9610u, rx_in, ry, rw_in, 22.0f * sc, sn->param_str, "type a name...",
                                                   input, focused_text_id, false, nullptr, ui_time_sec_);
                        ry += 26.0f * sc;
                        if (!link_hint.empty()) {
                            ui.text(rx_in, ry, renderer::ui_fit_label(ui, link_hint, 9.2f * sc, rw_in), 9.2f * sc,
                                    renderer::ui_alpha(col_accent, 0.85f));
                            ry += 16.0f * sc;
                        }
                    }
                }

                // Context-aware inline editors for every Blueprint node type!
                if (sn->kind == gameplay::BpNodeKind::CamSetPerspective) {
                    ui.text(rx_in, ry, "Target Perspective:", 10.0f * sc, col_muted);
                    ry += 15.0f * sc;
                    for (i32 pi = 0; pi < static_cast<i32>(gameplay::CameraPerspective::Count); ++pi) {
                        if (pill_btn(rx_in, ry, rw_in, 21.0f * sc,
                                     gameplay::to_string(static_cast<gameplay::CameraPerspective>(pi)),
                                     sn->param_int == pi, col_accent, 9.8f)) {
                            sn->param_int = pi;
                        }
                        ry += 23.0f * sc;
                    }
                } else if (sn->kind == gameplay::BpNodeKind::AnimPlaySlot ||
                           sn->kind == gameplay::BpNodeKind::AnimPlayUpperBody) {
                    const auto cur_sl = static_cast<gameplay::AnimSlot>(
                        std::clamp(sn->param_int, 0, static_cast<i32>(gameplay::kAnimSlotCount) - 1));
                    ui.text(rx_in, ry, std::string("Slot: ") + gameplay::to_string(cur_sl), 10.5f * sc, renderer::kNovaStudioTheme.accent_text);
                    ry += 16.0f * sc;
                    const f32 hw = (rw_in - 4.0f * sc) * 0.5f;
                    if (pill_btn(rx_in, ry, hw, 21.0f * sc, "< Prev Slot", false, col_accent, 9.8f)) {
                        sn->param_int = (sn->param_int + static_cast<i32>(gameplay::kAnimSlotCount) - 1) %
                                        static_cast<i32>(gameplay::kAnimSlotCount);
                    }
                    if (pill_btn(rx_in + hw + 4.0f * sc, ry, hw, 21.0f * sc, "Next Slot >", false, col_accent, 9.8f)) {
                        sn->param_int = (sn->param_int + 1) % static_cast<i32>(gameplay::kAnimSlotCount);
                    }
                    ry += 26.0f * sc;
                    slider_row(9101, rx_in, ry, rw_in, 21.0f * sc, "Blend In", sn->param_float, 0.0f, 0.6f, col_accent, "%.2fs");
                    ry += 25.0f * sc;
                    slider_row(9102, rx_in, ry, rw_in, 21.0f * sc, "Play Rate", sn->param_float2, 0.25f, 2.5f, col_accent, "%.2fx");
                    ry += 26.0f * sc;
                } else if (sn->kind == gameplay::BpNodeKind::AudioPlayCue) {
                    const auto cur_c = static_cast<gameplay::PawnAudioCue>(
                        std::clamp(sn->param_int, 0, static_cast<i32>(gameplay::kPawnAudioCueCount) - 1));
                    ui.text(rx_in, ry, std::string("Cue: ") + gameplay::to_string(cur_c), 10.5f * sc, col_amber);
                    ry += 16.0f * sc;
                    const f32 hw = (rw_in - 4.0f * sc) * 0.5f;
                    if (pill_btn(rx_in, ry, hw, 21.0f * sc, "< Prev Cue", false, col_amber, 9.8f)) {
                        sn->param_int = (sn->param_int + static_cast<i32>(gameplay::kPawnAudioCueCount) - 1) %
                                        static_cast<i32>(gameplay::kPawnAudioCueCount);
                    }
                    if (pill_btn(rx_in + hw + 4.0f * sc, ry, hw, 21.0f * sc, "Next Cue >", false, col_amber, 9.8f)) {
                        sn->param_int = (sn->param_int + 1) % static_cast<i32>(gameplay::kPawnAudioCueCount);
                    }
                    ry += 26.0f * sc;
                    slider_row(9103, rx_in, ry, rw_in, 21.0f * sc, "Volume", sn->param_float, 0.0f, 1.5f, col_amber, "%.2f");
                    ry += 26.0f * sc;
                } else if (sn->kind == gameplay::BpNodeKind::GetPawnFlag) {
                    const char* flags[7] = {"IsMoving", "IsGrounded", "IsSprinting", "IsCrouching", "IsSliding", "IsAiming", "IsTPS"};
                    for (int fi = 0; fi < 7; ++fi) {
                        if (pill_btn(rx_in, ry, rw_in, 20.0f * sc, flags[fi], sn->param_int == fi, col_accent, 9.8f)) {
                            sn->param_int = fi;
                        }
                        ry += 22.0f * sc;
                    }
                } else if (sn->kind == gameplay::BpNodeKind::MathCompareFloat) {
                    const char* ops[5] = {">", "<", ">=", "<=", "=="};
                    const f32 ow = (rw_in - 12.0f * sc) / 5.0f;
                    for (int oi = 0; oi < 5; ++oi) {
                        if (pill_btn(rx_in + static_cast<f32>(oi) * (ow + 3.0f * sc), ry, ow, 21.0f * sc,
                                     ops[oi], sn->param_int == oi, col_green, 10.0f)) {
                            sn->param_int = oi;
                        }
                    }
                    ry += 26.0f * sc;
                    slider_row(9104, rx_in, ry, rw_in, 21.0f * sc, "Compare B", sn->param_float, -20.0f, 30.0f, col_green, "%.2f");
                    ry += 26.0f * sc;
                } else if (sn->kind == gameplay::BpNodeKind::LocoSetStrafeMode ||
                           sn->kind == gameplay::BpNodeKind::LocoSetTurnInPlace ||
                           sn->kind == gameplay::BpNodeKind::AnimSetMotionAssist ||
                           sn->kind == gameplay::BpNodeKind::VarSetBool) {
                    const char* lbl_on = sn->kind == gameplay::BpNodeKind::LocoSetStrafeMode ? "Strafe: ON (face camera)"
                                       : sn->kind == gameplay::BpNodeKind::LocoSetTurnInPlace ? "Turn In Place: ON"
                                       : sn->kind == gameplay::BpNodeKind::AnimSetMotionAssist ? "Motion Assist: ON" : "Value: TRUE";
                    const char* lbl_off = sn->kind == gameplay::BpNodeKind::LocoSetStrafeMode ? "Strafe: OFF (face run dir)"
                                        : sn->kind == gameplay::BpNodeKind::LocoSetTurnInPlace ? "Turn In Place: OFF"
                                        : sn->kind == gameplay::BpNodeKind::AnimSetMotionAssist ? "Motion Assist: OFF" : "Value: FALSE";
                    if (pill_btn(rx_in, ry, rw_in, 22.0f * sc, sn->param_bool ? lbl_on : lbl_off, sn->param_bool, col_accent, 10.0f)) {
                        sn->param_bool = !sn->param_bool;
                    }
                    ry += 27.0f * sc;
                    if (sn->kind == gameplay::BpNodeKind::LocoSetTurnInPlace) {
                        slider_row(9111, rx_in, ry, rw_in, 21.0f * sc, "Threshold", sn->param_float, 20.0f, 170.0f, col_accent, "%.0f deg");
                        ry += 26.0f * sc;
                    } else if (sn->kind == gameplay::BpNodeKind::AnimSetMotionAssist) {
                        slider_row(9112, rx_in, ry, rw_in, 21.0f * sc, "Strength", sn->param_float, 0.0f, 2.0f, col_accent, "%.2f x");
                        ry += 26.0f * sc;
                    }
                } else if (sn->kind == gameplay::BpNodeKind::MoveAddImpulse) {
                    slider_row(9105, rx_in, ry, rw_in, 21.0f * sc, "Impulse X", sn->param_vec3.x, -15.0f, 15.0f, col_amber, "%.1f");
                    ry += 24.0f * sc;
                    slider_row(9106, rx_in, ry, rw_in, 21.0f * sc, "Impulse Y", sn->param_vec3.y, -15.0f, 20.0f, col_green, "%.1f");
                    ry += 24.0f * sc;
                    slider_row(9107, rx_in, ry, rw_in, 21.0f * sc, "Impulse Z", sn->param_vec3.z, -15.0f, 15.0f, col_accent, "%.1f");
                    ry += 26.0f * sc;
                } else if (sn->kind == gameplay::BpNodeKind::CamAddShake ||
                           sn->kind == gameplay::BpNodeKind::CamSetDistance ||
                           sn->kind == gameplay::BpNodeKind::CamSetFov ||
                           sn->kind == gameplay::BpNodeKind::MoveSetSpeedScale ||
                           sn->kind == gameplay::BpNodeKind::MoveSetGravityScale ||
                           sn->kind == gameplay::BpNodeKind::FlowCooldown ||
                           sn->kind == gameplay::BpNodeKind::FlowDelay ||
                           sn->kind == gameplay::BpNodeKind::AnimSetPlayRate ||
                           sn->kind == gameplay::BpNodeKind::AnimSetAimWeight ||
                           sn->kind == gameplay::BpNodeKind::AnimRecoilKick ||
                           sn->kind == gameplay::BpNodeKind::PawnModifyHealth ||
                           sn->kind == gameplay::BpNodeKind::VarSetFloat) {
                    const f32 lo = (sn->kind == gameplay::BpNodeKind::CamSetFov) ? 40.0f
                                 : (sn->kind == gameplay::BpNodeKind::PawnModifyHealth) ? -100.0f : 0.0f;
                    const f32 hi = (sn->kind == gameplay::BpNodeKind::CamSetFov) ? 110.0f
                                 : (sn->kind == gameplay::BpNodeKind::PawnModifyHealth) ? 100.0f
                                 : (sn->kind == gameplay::BpNodeKind::CamSetDistance) ? 8.0f : 3.0f;
                    slider_row(9108, rx_in, ry, rw_in, 22.0f * sc, "Value", sn->param_float, lo, hi, hc, "%.2f");
                    ry += 27.0f * sc;
                }

                // Test Fire button for Event nodes!
                if (gameplay::blueprint_node_category(sn->kind) == gameplay::BpNodeCategory::Event) {
                    if (pill_btn(rx_in, ry, rw_in, 24.0f * sc, "Test Fire Event Now", true, col_amber, 10.2f)) {
                        std::vector<gameplay::PawnAudioEvent> test_aud;
                        std::vector<gameplay::PawnActionEvent> test_act;
                        gameplay::BpExecContext bctx{&pawn_sys_.movement, &pawn_sys_.camera, &pawn_sys_.audio,
                                                     &pawn_sys_.state, &pawn_sys_.animator, &test_aud, &test_act, 0.016f};
                        if (sn->kind == gameplay::BpNodeKind::EventOnUiCommand ||
                            sn->kind == gameplay::BpNodeKind::EventOnSignal) {
                            pawn_sys_.blueprint.trigger_named_event(sn->kind, sn->param_str, bctx);
                        } else {
                            pawn_sys_.blueprint.trigger_event(sn->kind, bctx);
                        }
                        dispatch_pawn_audio_events(test_aud);
                    }
                    ry += 29.0f * sc;
                }

                if (pill_btn(rx_in, ry, rw_in, 22.0f * sc, "Delete Selected Node", false, col_danger, 10.0f)) {
                    const u32 del_id = sn->id;
                    pawn_sys_.blueprint.remove_node(del_id);
                    pawn_ui_.selected_node = 0;
                }
            } else {
                ui.text(rx_in, ry, "LIVE PAWN TELEMETRY", 10.5f * sc, renderer::kNovaStudioTheme.accent_text);
                ry += 18.0f * sc;
                auto kv = [&](const char* k, const std::string& v, const Vec4& vc) {
                    ui.text(rx_in, ry, k, 10.0f * sc, col_muted);
                    const f32 vw = ui.measure_text(v, 10.0f * sc);
                    ui.text(rx_in + rw_in - vw, ry, v, 10.0f * sc, vc);
                    ry += 16.0f * sc;
                };
                kv("Nodes / Wires:", std::format("{} / {}", pawn_sys_.blueprint.nodes().size(), pawn_sys_.blueprint.wires().size()), col_text);
                kv("Perspective:", gameplay::to_string(pawn_sys_.camera.perspective), col_accent);
                kv("Stance:", gameplay::to_string(pawn_sys_.state.stance), col_accent);
                kv("Anim State:", pawn_sys_.state.active_state_name, col_green);
                kv("Speed:", std::format("{:.2f} m/s", pawn_sys_.state.horizontal_speed), col_accent);
                kv("Stamina:", std::format("{:.0f}%", pawn_sys_.state.stamina), col_amber);
                kv("Health:", std::format("{:.0f} / {:.0f}", pawn_sys_.state.health, pawn_sys_.state.max_health), col_green);
                ry += 6.0f * sc;
                ui.text(rx_in, ry, "Click any node on the canvas", 9.6f * sc, col_muted);
                ry += 13.0f * sc;
                ui.text(rx_in, ry, "to edit its parameters.", 9.6f * sc, col_muted);
            }
            ui.pop_clip();
            } // end if (show_r)
            if (pending_fix) {
                if (pawn_sys_.blueprint.apply_fix(*pending_fix)) {
                    if (pending_fix->fix == gameplay::BpIssueFix::DeleteNode && pawn_ui_.selected_node == pending_fix->node_id) {
                        pawn_ui_.selected_node = 0;
                    }
                    toast(pending_fix->fix == gameplay::BpIssueFix::DeleteNode ? "Fixed: node deleted" : "Fixed: wire removed");
                }
            }
        }
        // =====================================================================
        // TAB 1: CHARACTER MODEL & ANIMATION RETARGET STUDIO ("إدراج حركات أسهل")
        // =====================================================================
        else if (pawn_ui_.active_tab == 1) {
            const f32 col_l_w = std::clamp(cw * 0.34f, 260.0f * sc, 350.0f * sc);
            const f32 col_r_x = cx + col_l_w + 10.0f * sc;
            const f32 col_r_w = std::max(260.0f * sc, cw - col_l_w - 10.0f * sc);

            // Left: Spacious Character Model + External Animations + Collapsible Foot IK
            ui.rect_rounded(cx, body_y, col_l_w, body_h, 7.0f * sc, col_bg, col_border, 1.0f * sc);
            if (hit(cx, body_y, col_l_w, body_h) && std::abs(input.wheel_delta()) > 1e-4f) {
                pawn_ui_.anim_left_scroll = std::max(0.0f, pawn_ui_.anim_left_scroll - input.wheel_delta() * 40.0f * sc);
            }
            ui.push_clip(cx + 2.0f * sc, body_y + 2.0f * sc, col_l_w - 4.0f * sc, body_h - 4.0f * sc);
            const f32 ly_start = body_y + 12.0f * sc - pawn_ui_.anim_left_scroll;
            f32 ly = ly_start;
            const f32 lx = cx + 12.0f * sc;
            const f32 lw = col_l_w - 26.0f * sc;

            ui.text(lx, ly, "CHARACTER MODEL", 12.0f * sc, renderer::kNovaStudioTheme.accent_text);
            ly += 22.0f * sc;
            const bool has_existing_anims = pawn_sys_.animator.has_character() && !pawn_sys_.animator.clips().empty();
            if (has_existing_anims) {
                if (pill_btn(lx, ly, lw, 34.0f * sc, "Swap Character (Keep TPS Anims)", true, col_green, 12.0f)) {
                    const auto files = open_model_files_dialog();
                    if (!files.empty()) {
                        load_pawn_character_file(files[0], world, /*keep_existing_anims=*/true);
                    }
                }
                if (hit(lx, ly, lw, 34.0f * sc)) {
                    uictx.set_tooltip("Swaps to another Mixamo/Humanoid .glb/.fbx while keeping & retargeting all current TPS animations!");
                }
                ly += 38.0f * sc;
            }
            if (pill_btn(lx, ly, lw, has_existing_anims ? 28.0f * sc : 34.0f * sc,
                         has_existing_anims ? "+ Load Fresh Character (Reset Anims)" : "+ Load Character (.glb / .fbx)",
                         !has_existing_anims, col_accent, has_existing_anims ? 11.2f : 12.2f)) {
                const auto files = open_model_files_dialog();
                if (!files.empty()) {
                    load_pawn_character_file(files[0], world, /*keep_existing_anims=*/false);
                }
            }
            ly += (has_existing_anims ? 34.0f : 40.0f) * sc;
            if (pill_btn(lx, ly, lw, 30.0f * sc, "Load Starter TPS Hero Pack", false, col_green, 11.6f)) {
                (void)load_tps_locomotion_pack(world);
            }
            if (hit(lx, ly, lw, 30.0f * sc)) {
                uictx.set_tooltip("Loads the starter character + 12 TPS locomotion clips automatically.");
            }
            ly += 38.0f * sc;

            if (pawn_sys_.animator.has_character()) {
                ui.rect_rounded(lx, ly, lw, 68.0f * sc, 6.0f * sc, col_card, renderer::ui_alpha(col_green, 0.55f), 1.2f * sc);
                ui.text(lx + 10.0f * sc, ly + 8.0f * sc,
                        renderer::ui_fit_label(ui, pawn_sys_.animator.character_name(), 12.5f * sc, lw - 20.0f * sc),
                        12.5f * sc, col_text);
                ui.text(lx + 10.0f * sc, ly + 28.0f * sc,
                        std::format("Bones: {} / 22   |   Clips: {}",
                                    pawn_sys_.animator.detected_humanoid_bone_count(),
                                    pawn_sys_.animator.clips().size()),
                        11.0f * sc, col_green);
                ui.text(lx + 10.0f * sc, ly + 46.0f * sc,
                        std::format("State: {}  ({:.1f}s)",
                                    pawn_sys_.state.active_state_name,
                                    pawn_sys_.state.active_clip_duration),
                        10.6f * sc, col_muted);
                ly += 76.0f * sc;
            } else {
                ui.rect_rounded(lx, ly, lw, 34.0f * sc, 6.0f * sc, col_card, col_border, 1.0f * sc);
                ui.text(lx + 10.0f * sc, uictx.text_y(ly, 34.0f * sc, 11.2f * sc),
                        "Default Capsule (Load a .glb above)", 11.2f * sc, col_muted);
                ly += 42.0f * sc;
            }

            f32 ch_h = pawn_sys_.animator.target_height();
            if (slider_row(9201, lx, ly, lw, 28.0f * sc, "Height", ch_h, 0.9f, 2.5f, col_accent, "%.2f m")) {
                pawn_sys_.animator.set_target_height(ch_h);
                update_pawn_character_skinning(world);
            }
            ly += 36.0f * sc;

            if (pawn_sys_.animator.has_character()) {
                if (pill_btn(lx, ly, lw, 32.0f * sc, pose_ui_.active ? "Exit 3D Pose Mode [Esc]" : "Open 3D Pose Editor (IK / FK)",
                             pose_ui_.active, col_cyan, 11.8f)) {
                    if (pose_ui_.active) stop_pose_editor();
                    else start_pose_editor();
                }
                ly += 36.0f * sc;
                const f32 rbw = (lw - 6.0f * sc) * 0.5f;
                if (pill_btn(lx, ly, rbw, 26.0f * sc, "Reset Clip", false, col_amber, 10.6f)) {
                    reset_current_clip_to_default();
                }
                if (pill_btn(lx + rbw + 6.0f * sc, ly, rbw, 26.0f * sc, "Reset ALL Anims", false, col_danger, 10.6f)) {
                    reset_all_animations_to_default();
                }
                ly += 32.0f * sc;
            }
            if (pawn_sys_.animator.has_armed_set()) {
                const bool armed = pawn_sys_.animator.is_armed();
                if (pill_btn(lx, ly, lw, 28.0f * sc, armed ? "Weapon: DRAWN [1]" : "Weapon: HOLSTERED [1]",
                             armed, col_amber, 11.4f)) {
                    pawn_sys_.set_armed(!armed);
                }
                ly += 34.0f * sc;
            }

            // Collapsible Motion & Foot IK Settings (keeps left panel clean & uncluttered!)
            if (pill_btn(lx, ly, lw, 28.0f * sc,
                         pawn_ui_.show_ik_advanced ? "v  Motion & Foot IK Settings" : ">  Motion & Foot IK Settings",
                         pawn_ui_.show_ik_advanced, col_muted, 11.2f)) {
                pawn_ui_.show_ik_advanced = !pawn_ui_.show_ik_advanced;
            }
            ly += 34.0f * sc;
            if (pawn_ui_.show_ik_advanced) {
                if (pill_btn(lx, ly, lw, 26.0f * sc,
                             pawn_sys_.animator.procedural_fallback ? "Auto Procedural Motion: ON" : "Auto Procedural Motion: OFF",
                             pawn_sys_.animator.procedural_fallback, col_green, 11.0f)) {
                    pawn_sys_.animator.procedural_fallback = !pawn_sys_.animator.procedural_fallback;
                }
                ly += 31.0f * sc;
                if (pill_btn(lx, ly, lw, 26.0f * sc,
                             pawn_sys_.animator.foot_ik_enabled ? "Adaptive Foot IK (Floor/Stairs): ON" : "Adaptive Foot IK: OFF",
                             pawn_sys_.animator.foot_ik_enabled, col_accent, 10.6f)) {
                    pawn_sys_.animator.foot_ik_enabled = !pawn_sys_.animator.foot_ik_enabled;
                }
                ly += 30.0f * sc;
                if (pawn_sys_.animator.foot_ik_enabled) {
                    const f32 fw2 = (lw - 6.0f * sc) * 0.5f;
                    if (pill_btn(lx, ly, fw2, 24.0f * sc,
                                 pawn_sys_.animator.foot_ik_stair_adapt ? "Smart Stairs: ON" : "Smart Stairs: OFF",
                                 pawn_sys_.animator.foot_ik_stair_adapt, col_cyan, 9.8f)) {
                        pawn_sys_.animator.foot_ik_stair_adapt = !pawn_sys_.animator.foot_ik_stair_adapt;
                    }
                    if (pill_btn(lx + fw2 + 6.0f * sc, ly, fw2, 24.0f * sc,
                                 pawn_sys_.animator.foot_ik_ankle_align ? "Ankle Slope: ON" : "Ankle Slope: OFF",
                                 pawn_sys_.animator.foot_ik_ankle_align, col_green, 9.8f)) {
                        pawn_sys_.animator.foot_ik_ankle_align = !pawn_sys_.animator.foot_ik_ankle_align;
                    }
                    ly += 28.0f * sc;
                    slider_row(9202, lx, ly, lw, 24.0f * sc, "IK Reach", pawn_sys_.animator.foot_ik_max_reach, 0.10f, 0.85f, col_accent, "%.2f m");
                    ly += 28.0f * sc;
                    slider_row(9203, lx, ly, lw, 24.0f * sc, "IK Blend", pawn_sys_.animator.foot_ik_blend_speed, 2.0f, 30.0f, col_accent, "%.0f/s");
                    ly += 28.0f * sc;
                    slider_row(9204, lx, ly, lw, 24.0f * sc, "IK Lift Fade", pawn_sys_.animator.foot_ik_lift_fade, 0.05f, 0.50f, col_accent, "%.2f m");
                    ly += 28.0f * sc;
                    slider_row(9205, lx, ly, lw, 24.0f * sc, "Max Ankle Tilt", pawn_sys_.animator.foot_ik_max_ankle_deg, 0.0f, 48.0f, col_green, "%.0f deg");
                    ly += 26.0f * sc;
                    const std::string ik_st = pawn_sys_.animator.foot_ik_on_stairs()
                        ? std::format("STAIRS MODE | Pelvis {:+.2f}m | L {:+.2f} R {:+.2f}",
                                      pawn_sys_.animator.foot_ik_pelvis_offset(),
                                      pawn_sys_.animator.foot_ik_left_offset(),
                                      pawn_sys_.animator.foot_ik_right_offset())
                        : std::format("{} | Pelvis {:+.2f}m | L {:+.2f} R {:+.2f}",
                                      pawn_sys_.animator.foot_ik_active() ? "FLOOR/SLOPE IK" : "IDLE",
                                      pawn_sys_.animator.foot_ik_pelvis_offset(),
                                      pawn_sys_.animator.foot_ik_left_offset(),
                                      pawn_sys_.animator.foot_ik_right_offset());
                    ui.text(lx, ly, renderer::ui_fit_label(ui, ik_st, 9.6f * sc, lw), 9.6f * sc,
                            pawn_sys_.animator.foot_ik_on_stairs() ? col_cyan : col_muted);
                    ly += 20.0f * sc;
                }
            }

            // Joint Limits: Jolt swing-twist range-of-motion clamp on the final pose (always visible)
            {
                auto& an = pawn_sys_.animator;
                if (pill_btn(lx, ly, lw, 26.0f * sc,
                             an.joint_limits_enabled ? "Joint Limits (Jolt): ON" : "Joint Limits (Jolt): OFF",
                             an.joint_limits_enabled, col_green, 11.0f)) {
                    an.joint_limits_enabled = !an.joint_limits_enabled;
                }
                ly += 31.0f * sc;
                if (an.joint_limits_enabled) {
                    slider_row(9211, lx, ly, lw, 24.0f * sc, "Limit Strength", an.joint_limits_strength, 0.0f, 1.0f, col_green, "%.2f");
                    ly += 26.0f * sc;
                    const std::string jl = an.joint_limits_clamped() > 0
                        ? std::format("Clamped {} joint(s), worst {:.0f} deg out of range", an.joint_limits_clamped(),
                                      an.joint_limits_max_violation_deg())
                        : std::string("Pose inside human joint limits");
                    ui.text(lx, ly, jl, 10.5f * sc, an.joint_limits_clamped() > 0 ? col_amber : col_muted);
                    ly += 20.0f * sc;
                }
                // Arm Spread: opens the shoulders so idle arms do not hang against the body
                slider_row(9212, lx, ly, lw, 24.0f * sc, "Arm Spread (idle)", an.arm_spread_deg, 0.0f, 35.0f, col_green, "%.0f deg");
                ly += 26.0f * sc;
                slider_row(9213, lx, ly, lw, 24.0f * sc, "Arm Spread while moving", an.arm_spread_move, 0.0f, 1.0f, col_green, "%.2f");
                ly += 26.0f * sc;
            }

            ui.rect(lx, ly, lw, 1.0f * sc, col_border);
            ly += 12.0f * sc;
            ui.text(lx, ly, "ANIMATION CLIPS", 12.0f * sc, col_amber);
            ly += 22.0f * sc;
            if (pill_btn(lx, ly, lw, 32.0f * sc, "+ Import Animations (.glb / .fbx)", true, col_amber, 11.8f)) {
                const auto files = open_model_files_dialog();
                i32 total_added = 0;
                for (const auto& f : files) {
                    std::string err;
                    total_added += pawn_sys_.animator.import_animations_from_glb(f, gameplay::AnimSlot::Count, &err);
                }
                if (total_added > 0) {
                    toast(std::format("Auto-Retargeted {} animation clip(s) onto skeleton!", total_added));
                } else if (!files.empty()) {
                    toast("No compatible animation channels found (load a rigged character first).");
                }
            }
            ly += 38.0f * sc;

            ui.text(lx, ly, std::format("Loaded Clips ({})", pawn_sys_.animator.clips().size()), 11.0f * sc, col_muted);
            ly += 20.0f * sc;
            const auto& clips = pawn_sys_.animator.clips();
            for (usize ci = 0; ci < clips.size(); ++ci) {
                if (ly + 26.0f * sc >= body_y && ly <= body_y + body_h) {
                    const auto& c = clips[ci];
                    const std::string tag = std::format("{}  ({:.2f}s){}", c.name, c.duration, c.retargeted ? "  RTG" : "");
                    ui.rect_rounded(lx, ly, lw, 25.0f * sc, 5.0f * sc, col_card, col_border, 1.0f * sc);
                    ui.text(lx + 8.0f * sc, uictx.text_y(ly, 25.0f * sc, 11.0f * sc),
                            renderer::ui_fit_label(ui, tag, 11.0f * sc, lw - 16.0f * sc),
                            11.0f * sc, c.retargeted ? col_amber : col_text);
                }
                ly += 29.0f * sc;
            }
            const f32 content_h_l = (ly - ly_start) + 16.0f * sc;
            const f32 max_scroll_l = std::max(0.0f, content_h_l - body_h);
            pawn_ui_.anim_left_scroll = std::clamp(pawn_ui_.anim_left_scroll, 0.0f, max_scroll_l);
            if (max_scroll_l > 1.0f) {
                const f32 track_h = body_h - 10.0f * sc;
                const f32 thumb_h = std::max(28.0f * sc, track_h * (body_h / content_h_l));
                const f32 thumb_y = body_y + 5.0f * sc + (track_h - thumb_h) * (pawn_ui_.anim_left_scroll / max_scroll_l);
                ui.rect_rounded(cx + col_l_w - 6.0f * sc, thumb_y, 3.5f * sc, thumb_h, 2.0f * sc,
                                renderer::ui_alpha(col_accent, 0.55f));
            }
            ui.pop_clip();

            // Right: Clean Categorized Animation Slots (4-6 large readable cards per category!) OR Notifies
            ui.rect_rounded(col_r_x, body_y, col_r_w, body_h, 7.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(col_r_x + 2.0f * sc, body_y + 2.0f * sc, col_r_w - 4.0f * sc, body_h - 4.0f * sc);
            f32 ry = body_y + 12.0f * sc;
            const f32 rx_i = col_r_x + 12.0f * sc;
            const f32 rw_i = col_r_w - 24.0f * sc;
            const i32 n_clips = static_cast<i32>(pawn_sys_.animator.clips().size());

            // 4 Clean Category Pills: Locomotion | Air & Stance | Combat | Notifies
            {
                const f32 st_w = (rw_i - 18.0f * sc) * 0.25f;
                const std::string nlbl = std::format("Notifies ({})", pawn_sys_.animator.notifies().size());
                const char* cat_lbls[4] = {"Locomotion", "Air & Stance", "Combat & Action", nlbl.c_str()};
                const Vec4  cat_cols[4] = {col_green, col_cyan, col_accent, col_amber};
                for (int ci = 0; ci < 4; ++ci) {
                    if (pill_btn(rx_i + static_cast<f32>(ci) * (st_w + 6.0f * sc), ry, st_w, 30.0f * sc,
                                 cat_lbls[ci], pawn_ui_.anim_right_subtab == ci, cat_cols[ci], 11.6f)) {
                        pawn_ui_.anim_right_subtab = ci;
                    }
                }
                ry += 40.0f * sc;
            }

            if (pawn_ui_.anim_right_subtab < 3 && !pawn_sys_.animator.has_character() && !pawn_ui_.show_empty_slots) {
                // Clean Hero Onboarding Empty State (replaces confusing wall of empty procedural slots!)
                const f32 ecw = std::min(460.0f * sc, rw_i - 20.0f * sc);
                const f32 ech = 262.0f * sc;
                const f32 ecx = rx_i + (rw_i - ecw) * 0.5f;
                const f32 ecy = ry + std::max(14.0f * sc, (body_y + body_h - ry - ech) * 0.35f);
                ui.rect_rounded(ecx, ecy, ecw, ech, 10.0f * sc, col_card, renderer::ui_alpha(col_accent, 0.45f), 1.3f * sc);

                f32 ey = ecy + 20.0f * sc;
                const f32 ex = ecx + 24.0f * sc;
                const f32 ew = ecw - 48.0f * sc;
                ui.text(ex, ey, "Set Up Your Main Character", 16.0f * sc, col_text);
                ey += 26.0f * sc;
                ui.text(ex, ey, "Load any rigged .glb / .fbx character or try the ready-to-play", 11.8f * sc, col_muted);
                ey += 17.0f * sc;
                ui.text(ex, ey, "Starter Hero Pack to unlock Animation Slots & Anim Graph.", 11.8f * sc, col_muted);
                ey += 28.0f * sc;

                if (pill_btn(ex, ey, ew, 36.0f * sc, "+ Load Your Character (.glb / .fbx)", true, col_accent, 12.6f)) {
                    const auto files = open_model_files_dialog();
                    if (!files.empty()) load_pawn_character_file(files[0], world);
                }
                ey += 44.0f * sc;
                if (pill_btn(ex, ey, ew, 34.0f * sc, "Load Starter TPS Hero Pack  (12 Animations Ready)", true, col_green, 12.0f)) {
                    (void)load_tps_locomotion_pack(world);
                }
                ey += 44.0f * sc;
                ui.text(ex, ey, "1. Load Character   ->   2. Assign Clips   ->   3. Edit Anim Graph", 10.8f * sc, col_cyan);
                ey += 22.0f * sc;
                if (pill_btn(ex + (ew - 190.0f * sc) * 0.5f, ey, 190.0f * sc, 24.0f * sc,
                             "Show Procedural Slots Anyway", false, col_muted, 10.6f)) {
                    pawn_ui_.show_empty_slots = true;
                }
            } else if (pawn_ui_.anim_right_subtab < 3) {
                std::vector<gameplay::AnimSlot> shown_slots;
                if (pawn_ui_.anim_right_subtab == 0) {
                    shown_slots = {gameplay::AnimSlot::Idle, gameplay::AnimSlot::Walk,
                                   gameplay::AnimSlot::Run,  gameplay::AnimSlot::Sprint};
                } else if (pawn_ui_.anim_right_subtab == 1) {
                    shown_slots = {gameplay::AnimSlot::JumpStart, gameplay::AnimSlot::Fall,
                                   gameplay::AnimSlot::Land,      gameplay::AnimSlot::CrouchIdle,
                                   gameplay::AnimSlot::CrouchWalk, gameplay::AnimSlot::Slide};
                } else {
                    shown_slots = {gameplay::AnimSlot::AimIdle,  gameplay::AnimSlot::Shoot,
                                   gameplay::AnimSlot::Reload,   gameplay::AnimSlot::Melee,
                                   gameplay::AnimSlot::Interact, gameplay::AnimSlot::Custom1};
                }

                const int cols = (rw_i >= 520.0f * sc) ? 2 : 1;
                const f32 gap = 10.0f * sc;
                const f32 card_w = (rw_i - static_cast<f32>(cols - 1) * gap) / static_cast<f32>(cols);
                const f32 card_h = 88.0f * sc;

                for (usize si = 0; si < shown_slots.size(); ++si) {
                    const auto slot = shown_slots[si];
                    auto& bind = pawn_sys_.animator.slot_bindings()[static_cast<usize>(slot)];
                    const int col = static_cast<int>(si) % cols;
                    const int row = static_cast<int>(si) / cols;
                    const f32 kx = rx_i + static_cast<f32>(col) * (card_w + gap);
                    const f32 ky = ry + static_cast<f32>(row) * (card_h + gap);
                    if (ky + card_h > body_y + body_h - 6.0f * sc) break;

                    const bool is_prev = (pawn_ui_.preview_slot == static_cast<i32>(slot));
                    const bool bound = (bind.clip_index >= 0 && bind.clip_index < n_clips);
                    ui.rect_rounded(kx, ky, card_w, card_h, 7.0f * sc, col_card,
                                    is_prev ? col_green : (bound ? renderer::ui_alpha(col_accent, 0.55f) : col_border),
                                    (is_prev ? 1.6f : 1.0f) * sc);

                    // Top row: Bold Slot Title + Clear Labeled [Prev] [Next] [Preview] Buttons
                    ui.text(kx + 12.0f * sc, ky + 10.0f * sc, gameplay::to_string(slot), 13.2f * sc,
                            bound ? col_text : renderer::ui_alpha(col_text, 0.85f));

                    const f32 prev_btn_w = 68.0f * sc;
                    const f32 step_btn_w = 40.0f * sc;
                    const f32 b_y = ky + 7.0f * sc;
                    const f32 b_h = 24.0f * sc;
                    const f32 bx_play = kx + card_w - prev_btn_w - 10.0f * sc;
                    const f32 bx_next = bx_play - step_btn_w - 4.0f * sc;
                    const f32 bx_prev = bx_next - step_btn_w - 4.0f * sc;

                    if (pill_btn(bx_prev, b_y, step_btn_w, b_h, "Prev", false, col_accent, 10.6f) && n_clips > 0) {
                        bind.clip_index = (bind.clip_index <= -1) ? (n_clips - 1) : (bind.clip_index - 1);
                    }
                    if (pill_btn(bx_next, b_y, step_btn_w, b_h, "Next", false, col_accent, 10.6f) && n_clips > 0) {
                        bind.clip_index = (bind.clip_index + 1 >= n_clips) ? -1 : (bind.clip_index + 1);
                    }
                    if (pill_btn(bx_play, b_y, prev_btn_w, b_h, is_prev ? "Playing" : "Preview", is_prev, col_green, 10.8f)) {
                        pawn_ui_.preview_slot = is_prev ? -1 : static_cast<i32>(slot);
                        if (!is_prev) {
                            pawn_sys_.animator.trigger_slot_override(slot, 0.14f, bind.play_rate);
                        }
                    }

                    // Middle row: Assigned clip badge
                    const std::string clip_lbl = bound
                        ? ("Clip: " + pawn_sys_.animator.clips()[static_cast<usize>(bind.clip_index)].name)
                        : "Clip: Auto Procedural (no .glb assigned)";
                    ui.text(kx + 12.0f * sc, ky + 36.0f * sc,
                            renderer::ui_fit_label(ui, clip_lbl, 11.4f * sc, card_w - 24.0f * sc),
                            11.4f * sc, bound ? col_cyan : col_muted);

                    // Bottom row: Spacious Speed slider
                    slider_row(9220 + static_cast<int>(slot), kx + 10.0f * sc, ky + 56.0f * sc, card_w - 20.0f * sc, 23.0f * sc,
                               "Playback Speed", bind.play_rate, 0.25f, 2.5f, col_accent, "%.2fx");
                }
            } else {
                // Full Animation Notify Timeline & Property Editor
                const i32 cur_ci = pawn_sys_.animator.preview_clip_index();
                const std::string cur_clip =
                    (cur_ci >= 0 && cur_ci < n_clips)
                        ? pawn_sys_.animator.clips()[static_cast<usize>(cur_ci)].name
                        : std::string("*");
                const f32 cur_dur = std::max(pawn_sys_.state.active_clip_duration, 0.001f);
                const f32 cur_phase = std::clamp(std::fmod(std::max(0.0f, pawn_sys_.state.active_clip_time), cur_dur) / cur_dur, 0.0f, 1.0f);

                ui.text(rx_i, ry,
                        std::format("ACTIVE CLIP: {}   |   TIME: {:.2f}s / {:.2f}s  ({:.0f}%)",
                                    cur_clip, pawn_sys_.state.active_clip_time, cur_dur, cur_phase * 100.0f),
                        10.2f * sc, col_text);
                ry += 17.0f * sc;

                // Visual timeline bar showing current playhead + colored markers for every notify
                const f32 tl_h = 24.0f * sc;
                ui.rect_rounded(rx_i, ry, rw_i, tl_h, 4.0f * sc, col_card, col_border, 1.0f * sc);
                const f32 ph_x = rx_i + cur_phase * rw_i;
                ui.rect(ph_x - 1.0f * sc, ry + 2.0f * sc, 2.0f * sc, tl_h - 4.0f * sc, col_green);
                auto& notifs = pawn_sys_.animator.notifies();
                for (usize ni = 0; ni < notifs.size(); ++ni) {
                    const auto& n = notifs[ni];
                    const Vec4 kc = (n.kind == gameplay::AnimNotifyKind::Sound)  ? col_green
                                  : (n.kind == gameplay::AnimNotifyKind::Hitbox) ? col_danger
                                  : (n.kind == gameplay::AnimNotifyKind::Vfx)    ? col_amber : col_accent;
                    const f32 mx_pin = rx_i + std::clamp(n.phase, 0.0f, 1.0f) * rw_i;
                    const bool sel = (pawn_ui_.selected_notify == static_cast<int>(ni));
                    ui.circle_filled(mx_pin, ry + tl_h * 0.5f, (sel ? 6.0f : 4.2f) * sc, kc, 12);
                    if (sel) ui.circle_outline(mx_pin, ry + tl_h * 0.5f, 7.5f * sc, 1.4f * sc, col_text, 12);
                }
                ry += tl_h + 7.0f * sc;

                // Quick-add buttons at current playhead phase
                const f32 bw4 = (rw_i - 18.0f * sc) * 0.25f;
                auto add_n = [&](gameplay::AnimNotifyKind k, const char* ev_name, const char* pstr, f32 pflt) {
                    gameplay::AnimNotify n{};
                    n.clip_name = cur_clip;
                    n.phase = cur_phase;
                    n.kind = k;
                    n.event_name = ev_name;
                    n.param_str = pstr;
                    n.param_float = pflt;
                    pawn_sys_.animator.add_notify(std::move(n));
                    pawn_ui_.selected_notify = static_cast<int>(pawn_sys_.animator.notifies().size()) - 1;
                    toast(std::format("Added {} notify '{}' @ {:.0f}%", gameplay::to_string(k), ev_name, cur_phase * 100.0f));
                };
                if (pill_btn(rx_i, ry, bw4, 22.0f * sc, "+ Sound", false, col_green, 9.6f)) {
                    add_n(gameplay::AnimNotifyKind::Sound, "FootstepLeft", "", 0.85f);
                }
                if (pill_btn(rx_i + (bw4 + 6.0f * sc), ry, bw4, 22.0f * sc, "+ Hitbox", false, col_danger, 9.6f)) {
                    add_n(gameplay::AnimNotifyKind::Hitbox, "MeleeHit", "RightHand", 25.0f);
                }
                if (pill_btn(rx_i + (bw4 + 6.0f * sc) * 2.0f, ry, bw4, 22.0f * sc, "+ VFX", false, col_amber, 9.6f)) {
                    add_n(gameplay::AnimNotifyKind::Vfx, "SparkBurst", "RightHand", 1.0f);
                }
                if (pill_btn(rx_i + (bw4 + 6.0f * sc) * 3.0f, ry, bw4, 22.0f * sc, "+ Event", false, col_accent, 9.6f)) {
                    add_n(gameplay::AnimNotifyKind::BlueprintEvent, "CustomNotify", "", 1.0f);
                }
                ry += 28.0f * sc;

                // Notify list (click to select & edit properties below)
                const f32 editor_reserve = 178.0f * sc;
                const f32 list_max_y = std::max(ry + 44.0f * sc, body_y + body_h - editor_reserve);
                i32 remove_idx = -1;
                if (notifs.empty()) {
                    ui.text(rx_i + 4.0f * sc, ry + 4.0f * sc,
                            "No AnimNotifies yet. Click + Sound / + Hitbox / + VFX / + Event to add one.",
                            9.6f * sc, col_muted);
                    ry += 24.0f * sc;
                } else {
                    for (usize ni = 0; ni < notifs.size(); ++ni) {
                        if (ry + 21.0f * sc > list_max_y) break;
                        const auto& n = notifs[ni];
                        const bool sel = (pawn_ui_.selected_notify == static_cast<int>(ni));
                        const Vec4 kc = (n.kind == gameplay::AnimNotifyKind::Sound)  ? col_green
                                      : (n.kind == gameplay::AnimNotifyKind::Hitbox) ? col_danger
                                      : (n.kind == gameplay::AnimNotifyKind::Vfx)    ? col_amber : col_accent;
                        const f32 row_w = rw_i - 26.0f * sc;
                        const bool rhov = hit(rx_i, ry, row_w, 20.0f * sc);
                        ui.rect_rounded(rx_i, ry, row_w, 20.0f * sc, 4.0f * sc,
                                        sel ? renderer::ui_tint(col_card, kc, 0.25f) : (rhov ? col_hover : col_card),
                                        sel ? kc : col_border, 1.0f * sc);
                        const std::string line = std::format("{}[{}] {} @ {:.0f}% -> {}  ({})",
                                                             n.enabled ? "" : "[OFF] ",
                                                             gameplay::to_string(n.kind), n.clip_name,
                                                             n.phase * 100.0f, n.event_name,
                                                             n.param_str.empty() ? std::format("{:.2f}", n.param_float) : n.param_str);
                        ui.text(rx_i + 6.0f * sc, uictx.text_y(ry, 20.0f * sc, 9.5f * sc),
                                renderer::ui_fit_label(ui, line, 9.5f * sc, row_w - 12.0f * sc),
                                9.5f * sc, n.enabled ? kc : col_muted);
                        if (rhov && lmb_p) {
                            pawn_ui_.selected_notify = static_cast<int>(ni);
                        }
                        if (pill_btn(rx_i + rw_i - 22.0f * sc, ry, 22.0f * sc, 20.0f * sc, "X", false, col_danger, 9.2f)) {
                            remove_idx = static_cast<i32>(ni);
                        }
                        ry += 22.0f * sc;
                    }
                }
                if (remove_idx >= 0) {
                    pawn_sys_.animator.remove_notify(static_cast<usize>(remove_idx));
                    if (pawn_ui_.selected_notify == remove_idx) pawn_ui_.selected_notify = -1;
                    else if (pawn_ui_.selected_notify > remove_idx) --pawn_ui_.selected_notify;
                }
                if (pawn_ui_.selected_notify >= static_cast<int>(notifs.size())) {
                    pawn_ui_.selected_notify = notifs.empty() ? -1 : static_cast<int>(notifs.size()) - 1;
                }

                // Inline Selected Notify Property Editor
                if (pawn_ui_.selected_notify >= 0 && pawn_ui_.selected_notify < static_cast<int>(notifs.size())) {
                    auto& sel_n = notifs[static_cast<usize>(pawn_ui_.selected_notify)];
                    f32 ey = std::max(ry + 6.0f * sc, body_y + body_h - editor_reserve + 4.0f * sc);
                    const f32 eh = std::max(140.0f * sc, body_y + body_h - ey - 6.0f * sc);
                    ui.rect_rounded(rx_i, ey, rw_i, eh, 5.0f * sc, col_card, renderer::ui_alpha(col_amber, 0.55f), 1.0f * sc);
                    f32 py = ey + 6.0f * sc;
                    const f32 px = rx_i + 8.0f * sc;
                    const f32 pw = rw_i - 16.0f * sc;
                    const f32 half_w = (pw - 8.0f * sc) * 0.5f;

                    // Row 1: Kind cycler + Enabled toggle + Test Fire
                    const f32 third_w = (pw - 12.0f * sc) / 3.0f;
                    if (pill_btn(px, py, third_w, 21.0f * sc,
                                 std::format("Kind: {}", gameplay::to_string(sel_n.kind)),
                                 true, col_amber, 9.6f)) {
                        const u8 nxt = static_cast<u8>((static_cast<u8>(sel_n.kind) + 1u) % static_cast<u8>(gameplay::AnimNotifyKind::Count));
                        sel_n.kind = static_cast<gameplay::AnimNotifyKind>(nxt);
                    }
                    if (pill_btn(px + third_w + 6.0f * sc, py, third_w, 21.0f * sc,
                                 sel_n.enabled ? "Enabled: ON" : "Enabled: OFF",
                                 sel_n.enabled, col_green, 9.6f)) {
                        sel_n.enabled = !sel_n.enabled;
                    }
                    if (pill_btn(px + (third_w + 6.0f * sc) * 2.0f, py, third_w, 21.0f * sc,
                                 "Test Fire Now", false, col_accent, 9.6f)) {
                        gameplay::FiredAnimNotify fn{};
                        fn.kind = sel_n.kind;
                        fn.event_name = sel_n.event_name;
                        fn.clip_name = sel_n.clip_name;
                        fn.param_str = sel_n.param_str;
                        fn.param_float = sel_n.param_float;
                        fn.phase = sel_n.phase;
                        fn.world_pos = pawn_sys_.state.feet_pos;
                        dispatch_pawn_anim_notifies({fn});
                        if (sel_n.kind == gameplay::AnimNotifyKind::Sound) {
                            gameplay::PawnAudioEvent aev{};
                            aev.cue = gameplay::PawnAudioCue::Interact;
                            aev.position = pawn_sys_.state.feet_pos;
                            aev.volume = std::clamp(sel_n.param_float > 0.0f ? sel_n.param_float : 0.85f, 0.05f, 2.0f);
                            aev.custom_wav_path = sel_n.param_str;
                            dispatch_pawn_audio_events({aev});
                        }
                        toast(std::format("Fired AnimNotify '{}'", sel_n.event_name));
                    }
                    py += 26.0f * sc;

                    // Row 2: Event Name + Clip Name
                    ui.text(px, py, "Event Name", 9.0f * sc, col_muted);
                    ui.text(px + half_w + 8.0f * sc, py, "Clip Name (* = any)", 9.0f * sc, col_muted);
                    py += 12.0f * sc;
                    (void)uictx.text_input_box(9620u, px, py, half_w, 22.0f * sc,
                                               sel_n.event_name, "e.g. MeleeHit / Reload", input, focused_text_id,
                                               true, nullptr, ui_time_sec_);
                    (void)uictx.text_input_box(9622u, px + half_w + 8.0f * sc, py, half_w, 22.0f * sc,
                                               sel_n.clip_name, "* or clip name", input, focused_text_id,
                                               true, nullptr, ui_time_sec_);
                    py += 26.0f * sc;

                    // Row 3: Socket or WAV path
                    ui.text(px, py, "Socket Name (e.g. RightHand) or Custom WAV Path", 9.0f * sc, col_muted);
                    py += 12.0f * sc;
                    (void)uictx.text_input_box(9621u, px, py, pw, 22.0f * sc,
                                               sel_n.param_str, "Optional socket or audio/*.wav", input, focused_text_id,
                                               true, nullptr, ui_time_sec_);
                    py += 27.0f * sc;

                    // Row 4: Phase slider + Value/Gain/Damage slider
                    slider_row(9240, px, py, half_w, 20.0f * sc, "Phase", sel_n.phase, 0.0f, 1.0f, col_amber, "%.2f");
                    slider_row(9241, px + half_w + 8.0f * sc, py, half_w, 20.0f * sc, "Param", sel_n.param_float, 0.0f, 100.0f, col_accent, "%.2f");
                }
            }
            ui.pop_clip();
        }
        // =====================================================================
        // TAB 2: TPS / FPS SPRING-ARM CAMERA & LOCOMOTION TUNER
        // =====================================================================
        else if (pawn_ui_.active_tab == 2) {
            const f32 hw = (cw - 8.0f * sc) * 0.5f;
            const f32 lx_p = cx;
            const f32 rx_p = cx + hw + 8.0f * sc;

            // Left Card: TPS / FPS Camera & Feel
            ui.rect_rounded(lx_p, body_y, hw, body_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(lx_p + 2.0f * sc, body_y + 2.0f * sc, hw - 4.0f * sc, body_h - 4.0f * sc);
            f32 ly = body_y + 8.0f * sc;
            const f32 lx = lx_p + 8.0f * sc;
            const f32 lw = hw - 16.0f * sc;

            ui.text(lx, ly, "CAMERA PERSPECTIVE  ([V] Toggle, [Q] Shoulder)", 10.6f * sc, renderer::kNovaStudioTheme.accent_text);
            ly += 18.0f * sc;

            auto& cam = pawn_sys_.camera;
            const f32 bw3 = (lw - 8.0f * sc) / 3.0f;
            if (pill_btn(lx, ly, bw3, 24.0f * sc, "FPS", cam.perspective == gameplay::CameraPerspective::FirstPerson, col_accent, 10.2f)) {
                cam.perspective = gameplay::CameraPerspective::FirstPerson;
            }
            if (pill_btn(lx + bw3 + 4.0f * sc, ly, bw3, 24.0f * sc, "TPS Right", cam.perspective == gameplay::CameraPerspective::ThirdPersonRight, col_accent, 10.2f)) {
                cam.perspective = gameplay::CameraPerspective::ThirdPersonRight;
                cam.preferred_tps = cam.perspective;
            }
            if (pill_btn(lx + (bw3 + 4.0f * sc) * 2.0f, ly, bw3, 24.0f * sc, "TPS Left", cam.perspective == gameplay::CameraPerspective::ThirdPersonLeft, col_accent, 10.2f)) {
                cam.perspective = gameplay::CameraPerspective::ThirdPersonLeft;
                cam.preferred_tps = cam.perspective;
            }
            ly += 28.0f * sc;

            const f32 bw2 = (lw - 4.0f * sc) * 0.5f;
            if (pill_btn(lx, ly, bw2, 22.0f * sc, "TPS Center", cam.perspective == gameplay::CameraPerspective::ThirdPersonCenter, col_accent, 10.0f)) {
                cam.perspective = gameplay::CameraPerspective::ThirdPersonCenter;
                cam.preferred_tps = cam.perspective;
            }
            if (pill_btn(lx + bw2 + 4.0f * sc, ly, bw2, 22.0f * sc, "Top-Down", cam.perspective == gameplay::CameraPerspective::TopDown, col_amber, 10.0f)) {
                cam.perspective = gameplay::CameraPerspective::TopDown;
                cam.preferred_tps = cam.perspective;
            }
            ly += 28.0f * sc;

            slider_row(9301, lx, ly, lw, 22.0f * sc, "TPS Arm Distance", cam.tps_distance, 1.5f, 7.5f, col_accent, "%.2f m"); ly += 26.0f * sc;
            slider_row(9302, lx, ly, lw, 22.0f * sc, "Shoulder Offset X", cam.tps_shoulder_x, -1.2f, 1.2f, col_accent, "%.2f m"); ly += 26.0f * sc;
            slider_row(9303, lx, ly, lw, 22.0f * sc, "Shoulder Height Y", cam.tps_shoulder_y, -0.4f, 0.8f, col_accent, "%.2f m"); ly += 26.0f * sc;
            slider_row(9304, lx, ly, lw, 22.0f * sc, "Camera Smooth Lag", cam.tps_lag_speed, 3.0f, 30.0f, col_accent, "%.1f"); ly += 26.0f * sc;
            slider_row(9305, lx, ly, lw, 22.0f * sc, "FPS Eye Height", cam.fps_eye_height, 1.0f, 2.1f, col_accent, "%.2f m"); ly += 26.0f * sc;
            slider_row(9306, lx, ly, lw, 22.0f * sc, "Base FOV (deg)", cam.fps_fov_deg, 50.0f, 105.0f, col_accent, "%.0f deg"); ly += 26.0f * sc;
            cam.tps_fov_deg = cam.fps_fov_deg - 4.0f;
            slider_row(9307, lx, ly, lw, 22.0f * sc, "Sprint FOV Kick", cam.sprint_fov_kick_deg, 0.0f, 18.0f, col_amber, "+%.1f"); ly += 26.0f * sc;
            slider_row(9308, lx, ly, lw, 22.0f * sc, "Head Bob Amp", cam.head_bob_amplitude, 0.0f, 0.06f, col_green, "%.3f"); ly += 26.0f * sc;

            if (pill_btn(lx, ly, lw, 22.0f * sc,
                         cam.allow_perspective_toggle ? "[V] Live FPS <-> TPS Toggle: ON" : "[V] Live FPS <-> TPS Toggle: OFF",
                         cam.allow_perspective_toggle, col_green, 10.0f)) {
                cam.allow_perspective_toggle = !cam.allow_perspective_toggle;
            }
            ui.pop_clip();

            // Right Card: Movement, Parkour & Physics
            ui.rect_rounded(rx_p, body_y, hw, body_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(rx_p + 2.0f * sc, body_y + 2.0f * sc, hw - 4.0f * sc, body_h - 4.0f * sc);
            f32 ry = body_y + 8.0f * sc;
            const f32 rx_i = rx_p + 8.0f * sc;
            const f32 rw_i = hw - 16.0f * sc;

            ui.text(rx_i, ry, "LOCOMOTION, CROUCH, SLIDE & PHYSICS", 10.6f * sc, renderer::kNovaStudioTheme.positive_text);
            ry += 18.0f * sc;
            auto& mv = pawn_sys_.movement;

            const f32 rbw = (rw_i - 4.0f * sc) * 0.5f;
            if (pill_btn(rx_i, ry, rbw, 22.0f * sc, "Orient to Move",
                         mv.tps_rotation == gameplay::RotationPolicy::OrientToMovement, col_green, 9.8f)) {
                mv.tps_rotation = gameplay::RotationPolicy::OrientToMovement;
            }
            if (pill_btn(rx_i + rbw + 4.0f * sc, ry, rbw, 22.0f * sc, "Combat Strafe",
                         mv.tps_rotation == gameplay::RotationPolicy::StrafeToCamera, col_amber, 9.8f)) {
                mv.tps_rotation = gameplay::RotationPolicy::StrafeToCamera;
            }
            ry += 28.0f * sc;

            slider_row(9320, rx_i, ry, rw_i, 22.0f * sc, "Walk Speed",   mv.walk_speed,   1.5f, 10.0f, col_green,  "%.1f m/s"); ry += 26.0f * sc;
            slider_row(9321, rx_i, ry, rw_i, 22.0f * sc, "Run Speed",    mv.run_speed,    2.5f, 14.0f, col_accent,   "%.1f m/s"); ry += 26.0f * sc;
            slider_row(9322, rx_i, ry, rw_i, 22.0f * sc, "Sprint Speed", mv.sprint_speed, 4.0f, 18.0f, col_amber,  "%.1f m/s"); ry += 26.0f * sc;
            slider_row(9323, rx_i, ry, rw_i, 22.0f * sc, "Crouch Speed", mv.crouch_speed, 1.0f,  6.0f, col_accent, "%.1f m/s"); ry += 26.0f * sc;
            slider_row(9324, rx_i, ry, rw_i, 22.0f * sc, "Slide Boost",  mv.slide_speed,  4.0f, 16.0f, col_accent, "%.1f m/s"); ry += 26.0f * sc;
            slider_row(9325, rx_i, ry, rw_i, 22.0f * sc, "Jump Height",  mv.jump_height,  0.4f,  3.5f, col_green,  "%.2f m");   ry += 26.0f * sc;
            slider_row(9326, rx_i, ry, rw_i, 22.0f * sc, "Gravity",      mv.gravity,      5.0f, 28.0f, col_accent, "%.1f");     ry += 26.0f * sc;
            slider_row(9327, rx_i, ry, rw_i, 22.0f * sc, "Coyote Time",  mv.coyote_time,  0.0f,  0.30f, col_accent,  "%.2f s");   ry += 26.0f * sc;

            if (pill_btn(rx_i, ry, rbw, 22.0f * sc,
                         mv.max_air_jumps > 0 ? "Double Jump: ON" : "Double Jump: OFF",
                         mv.max_air_jumps > 0, col_accent, 9.8f)) {
                mv.max_air_jumps = (mv.max_air_jumps > 0) ? 0 : 1;
            }
            if (pill_btn(rx_i + rbw + 4.0f * sc, ry, rbw, 22.0f * sc,
                         mv.enable_stamina ? "Stamina: ON" : "Stamina: Infinite",
                         mv.enable_stamina, col_amber, 9.8f)) {
                mv.enable_stamina = !mv.enable_stamina;
            }
            ui.pop_clip();
        }
        // =====================================================================
        // TAB 3: AUDIO FOLEY CUES (.WAV) & LIVE BONE SOCKETS
        // =====================================================================
        else if (pawn_ui_.active_tab == 3) {
            const f32 hw = (cw - 8.0f * sc) * 0.5f;
            const f32 rx_p = cx + hw + 8.0f * sc;

            // Left: Audio Cues + Custom WAV Pickers + Live Test Buttons
            ui.rect_rounded(cx, body_y, hw, body_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(cx + 2.0f * sc, body_y + 2.0f * sc, hw - 4.0f * sc, body_h - 4.0f * sc);
            f32 ly = body_y + 8.0f * sc;
            const f32 lx = cx + 8.0f * sc;
            const f32 lw = hw - 16.0f * sc;

            ui.text(lx, ly, "PAWN 3D AUDIO CUES  (BUILT-IN + CUSTOM .WAV)", 10.6f * sc, col_amber);
            ly += 18.0f * sc;
            slider_row(19501, lx, ly, lw, 22.0f * sc, "Pawn SFX Volume", pawn_sys_.audio.master_volume, 0.0f, 1.5f, col_amber, "%.2f");
            ly += 27.0f * sc;

            const gameplay::PawnAudioCue shown_cues[] = {
                gameplay::PawnAudioCue::FootstepLeft, gameplay::PawnAudioCue::Jump,
                gameplay::PawnAudioCue::LandSoft,     gameplay::PawnAudioCue::LandHard,
                gameplay::PawnAudioCue::Slide,        gameplay::PawnAudioCue::Fire,
                gameplay::PawnAudioCue::Reload,       gameplay::PawnAudioCue::Interact,
                gameplay::PawnAudioCue::CameraSwitch, gameplay::PawnAudioCue::Custom0,
            };
            for (usize i = 0; i < std::size(shown_cues); ++i) {
                if (ly + 24.0f * sc > body_y + body_h - 4.0f * sc) break;
                const auto cue = shown_cues[i];
                const usize ci = static_cast<usize>(cue);
                ui.rect_rounded(lx, ly, lw, 22.0f * sc, 4.0f * sc, col_card, col_border, 1.0f * sc);
                const std::string wav_name = pawn_sys_.audio.wav_paths[ci].empty()
                                                 ? "Built-In Foley"
                                                 : std::filesystem::path(pawn_sys_.audio.wav_paths[ci]).filename().string();
                ui.text(lx + 6.0f * sc, uictx.text_y(ly, 22.0f * sc, 9.8f * sc),
                        gameplay::to_string(cue), 9.8f * sc, col_text);
                ui.text(lx + 96.0f * sc, uictx.text_y(ly, 22.0f * sc, 9.2f * sc),
                        renderer::ui_fit_label(ui, wav_name, 9.2f * sc, std::max(30.0f * sc, lw - 196.0f * sc)),
                        9.2f * sc, pawn_sys_.audio.wav_paths[ci].empty() ? col_muted : col_green);

                if (pill_btn(lx + lw - 92.0f * sc, ly + 2.0f * sc, 46.0f * sc, 18.0f * sc, ".wav", false, col_amber, 9.2f)) {
                    const auto wp = open_wav_file_dialog();
                    if (!wp.empty()) {
                        pawn_sys_.audio.wav_paths[ci] = wp.generic_string();
                        pawn_wav_cache_.erase(pawn_sys_.audio.wav_paths[ci]);
                        toast(std::string("Assigned WAV -> ") + gameplay::to_string(cue));
                    }
                }
                if (pill_btn(lx + lw - 43.0f * sc, ly + 2.0f * sc, 40.0f * sc, 18.0f * sc, "Test", false, col_green, 9.2f)) {
                    gameplay::PawnAudioEvent te;
                    te.cue = cue;
                    te.position = last_cam_pos_;
                    te.volume = pawn_sys_.audio.master_volume * pawn_sys_.audio.cue_volumes[ci];
                    te.custom_wav_path = pawn_sys_.audio.wav_paths[ci];
                    dispatch_pawn_audio_events({te});
                }
                ly += 24.5f * sc;
            }
            ui.pop_clip();

            // Right: Live Bone Attachment Sockets
            ui.rect_rounded(rx_p, body_y, hw, body_h, 6.0f * sc, col_bg, col_border, 1.0f * sc);
            ui.push_clip(rx_p + 2.0f * sc, body_y + 2.0f * sc, hw - 4.0f * sc, body_h - 4.0f * sc);
            f32 ry = body_y + 8.0f * sc;
            const f32 rx_i = rx_p + 8.0f * sc;
            const f32 rw_i = hw - 16.0f * sc;

            ui.text(rx_i, ry, "BONE ATTACHMENT SOCKETS  (WEAPONS / CAMERA / FX)", 10.6f * sc, renderer::kNovaStudioTheme.accent_text);
            ry += 18.0f * sc;
            auto& socks = pawn_sys_.animator.sockets();
            if (socks.empty()) {
                ui.text(rx_i, ry, "Load a Character .glb in Tab 2 to auto-create sockets.", 9.8f * sc, col_muted);
            } else {
                for (usize si = 0; si < socks.size(); ++si) {
                    if (ry + 50.0f * sc > body_y + body_h - 4.0f * sc) break;
                    auto& s = socks[si];
                    ui.rect_rounded(rx_i, ry, rw_i, 46.0f * sc, 5.0f * sc, col_card, col_border, 1.0f * sc);
                    ui.text(rx_i + 7.0f * sc, ry + 5.0f * sc, s.name, 10.4f * sc, renderer::kNovaStudioTheme.accent_text);
                    const std::string binfo = (s.resolved_node >= 0)
                                                  ? ("Bone: " + s.bone_name)
                                                  : "Bone: (Not Found on Rig)";
                    ui.text(rx_i + 96.0f * sc, ry + 5.0f * sc,
                            renderer::ui_fit_label(ui, binfo, 9.4f * sc, rw_i - 104.0f * sc),
                            9.4f * sc, s.resolved_node >= 0 ? col_green : col_muted);
                    const f32 sw3 = (rw_i - 18.0f * sc) / 3.0f;
                    bool chg = false;
                    chg |= slider_row(9450 + static_cast<int>(si) * 3 + 0, rx_i + 5.0f * sc, ry + 23.0f * sc, sw3, 18.0f * sc, "X", s.local_offset.x, -0.5f, 0.5f, col_danger, "%.2f");
                    chg |= slider_row(9450 + static_cast<int>(si) * 3 + 1, rx_i + 9.0f * sc + sw3, ry + 23.0f * sc, sw3, 18.0f * sc, "Y", s.local_offset.y, -0.5f, 0.5f, col_green, "%.2f");
                    chg |= slider_row(9450 + static_cast<int>(si) * 3 + 2, rx_i + 13.0f * sc + sw3 * 2.0f, ry + 23.0f * sc, sw3, 18.0f * sc, "Z", s.local_offset.z, -0.5f, 0.5f, col_accent, "%.2f");
                    if (chg) pawn_sys_.animator.resolve_sockets();
                    ry += 50.0f * sc;
                }
            }
            ui.pop_clip();
#include "16b_ui_anim_graph.inl"
#include "16c_ui_pawn_controls.inl"
#include "16d_ui_smart_retarget.inl"

        uictx.end_floating_window(win_pawn_studio_);
    }

    // Drives the character live from the Anim Graph 2D BlendSpace Pad while Tab 4 is open.
    bool tick_anim_graph_preview_if_active(f32 dt) {
        if (!win_pawn_studio_.open || pawn_ui_.active_tab != 4 || !pawn_ui_.ag_pad_live) {
            return false;
        }
        pawn_sys_.tick_anim_graph_pad(dt, pawn_ui_.ag_pad_vec.x, pawn_ui_.ag_pad_vec.y,
                                      pawn_ui_.ag_pad_grounded, pawn_ui_.ag_pad_sprint,
                                      pawn_ui_.ag_pad_crouch, pawn_ui_.ag_pad_slide, pawn_ui_.ag_pad_aim);
        return true;
    }
