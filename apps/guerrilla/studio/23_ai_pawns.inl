public:
    // ============================================================================
    // NOVA Smart AI Pawns - enemies built from the SAME character, clips and pistol as the player pawn.
    // Each one is a full gameplay::PawnSystem (controller physics, locomotion + armed clip sets, aim alignment)
    // driven by a gameplay::AiPawnBrain (patrol / investigate / combat / search). Play Mode: [N] spawn one in
    // front of you, [Shift+N] remove all. The game loop ray-casts their shots and the player's bullets.
    // ============================================================================
    static constexpr usize kMaxAiPawns = 16;

    struct AiTemplate;
    struct AiNpc {
        gameplay::PawnSystem sys{};
        gameplay::AiPawnBrain brain{};
        std::vector<renderer::MeshId> meshes{};
        std::vector<std::vector<renderer::Vertex>> skin{};
        u32 frame = 0;
        f32 flinch = 0.0f;
        f32 melee_cd = 0.0f;
        u32 melee_combo = 0u;
        // Death: Jolt active ragdoll (16 parts) started from the live pose + the killing bullet's impulse
        const AiTemplate* tmpl = nullptr; // shared character, materials and weapon (owned by ai_templates_)
        std::unique_ptr<physics::ActiveRagdoll> ragdoll{};
        f32 rag_muscle = 0.0f;     // dying reflex: muscles fade from ~0.4 to limp
        Vec3 rag_feet{0.0f, 0.0f, 0.0f};
        f32 rag_yaw = 0.0f;
        std::array<physics::RagdollPartPose, physics::kRagdollPartCount> rag_filtered{};
        std::array<Vec3, physics::kRagdollPartCount> rag_target_pos{};
        std::array<math::Quat, physics::kRagdollPartCount> rag_target_rot{};
        physics::BodyId dropped_gun = physics::kInvalidBody;
        // Phase E.2: the Smart Actor (Enemy Guard) that spawned this pawn, so its rules can drive it
        // (PlayClip / StartRagdoll / RecoverRagdoll / Impulse). 0 = spawned without an owner.
        u64 owner_guid = 0;
        f32 knock_t = -1.0f;       // >= 0: knocked down (alive ragdoll from StartRagdoll), seconds since
        f32 knock_recover = 0.0f;  // get up after this many seconds (0 = only on RecoverRagdoll)
        gameplay::AiState last_state = gameplay::AiState::Patrol; // Phase G: state changes -> owner's graph events
    };
    struct AiWeaponPart {
        renderer::MeshId mesh{};
        renderer::MaterialId material{};
        Mat4 local = Mat4::identity();
    };

    [[nodiscard]] usize ai_count() const noexcept { return ai_npcs_.size(); }
    [[nodiscard]] usize ai_alive_count() const noexcept {
        usize n = 0;
        for (const auto& a : ai_npcs_) n += a->brain.alive() ? 1u : 0u;
        return n;
    }

    // Character + clips + pistol shared by AI clones. "" = the default TPS locomotion pack (with its armed pack);
    // otherwise an Assets-relative .nova.pawn.json chosen per Enemy Guard. Loaded once per asset; a pawn asset
    // that fails to load falls back to the default (reported once).
    struct AiTemplate {
        gameplay::PawnSystem sys{};
        std::vector<renderer::MaterialId> mats{};
        std::vector<AiWeaponPart> weapon_parts{};
    };

    const AiTemplate* ai_ensure_template(renderer::WorldRenderer& world, const std::string& pawn_rel = {}) {
        if (const auto it = ai_templates_.find(pawn_rel); it != ai_templates_.end()) return it->second.get();
        if (!pawn_rel.empty() && ai_template_failed_.contains(pawn_rel)) return ai_ensure_template(world, {});
        ensure_vfs_initialized();
        auto t = std::make_unique<AiTemplate>();
        std::string err = "manifest not found";
        bool ok = false;
        if (pawn_rel.empty()) {
            std::vector<std::filesystem::path> candidates;
            if (!asset_vfs_.root().empty()) candidates.push_back(asset_vfs_.root() / "Animations/TPS_Locomotion/tps_locomotion_manifest.json");
            candidates.push_back(std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "Animations/TPS_Locomotion/tps_locomotion_manifest.json");
            candidates.push_back("assets/Animations/TPS_Locomotion/tps_locomotion_manifest.json");
            for (const auto& mp : candidates) {
                std::error_code ec;
                if (!std::filesystem::exists(mp, ec)) continue;
                ok = t->sys.load_locomotion_pack(mp, &err);
                if (ok) break;
            }
            if (!ok) {
                toast("Smart AI: could not load the character pack (" + err + ")");
                return nullptr;
            }
        } else {
            err.clear();
            ok = t->sys.load_pawn_asset(asset_vfs_.root() / std::filesystem::path(pawn_rel), asset_vfs_.root(), &err);
            if (!ok) {
                ai_template_failed_.insert(pawn_rel);
                toast("Smart AI: pawn asset " + pawn_rel + " failed (" + (err.empty() ? "unreadable" : err) +
                      ") - using the default guard");
                return ai_ensure_template(world, {});
            }
        }
        if (!t->sys.animator.has_armed_set()) toast("Smart AI: no pistol pack found - AI will fight unarmed-looking");
        t->mats = world.upload_materials(t->sys.animator.model());
        t->sys.animator.release_cpu_images(); // GPU copies stay; every clone shares them
        t->sys.blueprint.clear();             // AI is driven by its brain, not by the player's graph
        t->sys.camera.perspective = gameplay::CameraPerspective::FirstPerson; // eye camera: aim from the head
        t->sys.camera.allow_perspective_toggle = false;
        t->sys.movement.tps_turn_in_place = false;
        if (!t->sys.weapon_model_path.empty()) {
            std::string werr;
            if (auto md = renderer::load_model(std::filesystem::path(t->sys.weapon_model_path), &werr, 1024)) {
                const auto wm = world.upload_materials(*md);
                for (const renderer::ModelPrimitive& prim : md->primitives) {
                    AiWeaponPart part;
                    part.mesh = world.upload(prim.mesh);
                    part.material = (prim.material >= 0 && static_cast<usize>(prim.material) < wm.size())
                                        ? wm[static_cast<usize>(prim.material)] : renderer::MaterialId{};
                    part.local = prim.transform;
                    t->weapon_parts.push_back(part);
                }
            }
        }
        const AiTemplate* out = t.get();
        ai_templates_[pawn_rel] = std::move(t);
        return out;
    }

    // Spawns one AI pawn at an exact world position & yaw (used by Enemy_Guard Smart Actors & Trigger Ambushes!)
    bool ai_spawn_at(renderer::WorldRenderer& world, Vec3 pos, f32 yaw_rad, bool silent = false,
                     const std::string& pawn_rel = {}, u64 owner_guid = 0) {
        if (ai_npcs_.size() >= kMaxAiPawns) {
            if (!silent) toast(std::format("Smart AI: maximum {} pawns", kMaxAiPawns));
            return false;
        }
        const AiTemplate* tmpl = ai_ensure_template(world, pawn_rel);
        if (!tmpl) return false;
        const u32 seed = 0x51EDu + static_cast<u32>(ai_spawn_counter_++) * 2654435761u;
        const Vec3 origin = pos; // the Enemy Guard's position: its patrol points are offsets from here
        pos.y = complex_ground_height_at(pos.x, pos.z, pos.y + 1.0f);

        auto npc = std::make_unique<AiNpc>();
        npc->tmpl = tmpl;
        npc->sys = tmpl->sys;
        npc->sys.begin_play(pos, yaw_rad);
        npc->sys.state.health = npc->sys.state.max_health;
        if (owner_guid != 0u) {
            if (const int oi = find_entity_by_guid(owner_guid); oi >= 0) {
                ai_apply_brain_settings(npc->brain.config, entities[static_cast<usize>(oi)].smart->ai_brain, origin);
            }
        }
        npc->brain.reset(pos, yaw_rad, seed); // after the config: health and the first patrol point come from it
        npc->owner_guid = owner_guid;

        const renderer::ModelData& md = npc->sys.animator.model();
        npc->sys.animator.evaluate_skinning(npc->skin, false);
        // Pooled GPU buffers are only reused by clones of the same character (same vertex layout).
        const auto pooled = std::find_if(ai_mesh_pool_.begin(), ai_mesh_pool_.end(),
                                         [tmpl](const AiMeshPoolEntry& p) { return p.tmpl == tmpl; });
        if (pooled != ai_mesh_pool_.end() && pooled->meshes.size() == md.primitives.size()) {
            npc->meshes = std::move(pooled->meshes);
            ai_mesh_pool_.erase(pooled);
            for (usize pi = 0; pi < npc->meshes.size(); ++pi) {
                if (npc->meshes[pi].id != 0 && pi < npc->skin.size() && !npc->skin[pi].empty()) {
                    world.update_vertices(npc->meshes[pi], npc->skin[pi]);
                }
            }
        } else {
            npc->meshes.resize(md.primitives.size());
            for (usize pi = 0; pi < md.primitives.size(); ++pi) {
                renderer::MeshData dyn = md.primitives[pi].mesh;
                if (pi < npc->skin.size() && npc->skin[pi].size() == dyn.vertices.size()) dyn.vertices = npc->skin[pi];
                npc->meshes[pi] = world.upload_dynamic(dyn);
            }
        }
        ai_npcs_.push_back(std::move(npc));
        if (!silent) toast(std::format("Smart AI Guard spawned ({} / {})", ai_npcs_.size(), kMaxAiPawns));
        return true;
    }

    // Phase G: an Enemy Guard's authored brain -> the pawn's AiConfig. Call before brain.reset().
    void ai_apply_brain_settings(gameplay::AiConfig& c, const nova::gameplay::actor::AiBrainSettings& b, const Vec3& origin) {
        using nova::gameplay::actor::AiPatrolMode;
        c.vision_range = std::clamp(b.vision_range, 1.0f, 200.0f);
        c.vision_fov_deg = std::clamp(b.vision_fov_deg, 10.0f, 360.0f);
        c.hearing_radius = std::clamp(b.hearing_radius, 0.0f, 200.0f);
        c.reaction_time = std::clamp(b.reaction_time, 0.0f, 5.0f);
        c.health = std::clamp(b.health, 1.0f, 10000.0f);
        c.damage = std::clamp(b.damage, 0.0f, 1000.0f);
        c.fire_range = std::clamp(b.fire_range, 2.0f, 200.0f);
        c.preferred_range_max = std::min(15.0f, c.fire_range * 0.8f); // never hold back beyond where it can shoot
        c.preferred_range_min = std::min(7.0f, c.preferred_range_max * 0.5f);
        c.spread_best_deg = std::clamp(b.accuracy_deg, 0.1f, 25.0f);
        c.spread_start_deg = c.spread_best_deg * 3.9f; // same first-shot / settled ratio as the default 7 / 1.8
        c.search_time = std::clamp(b.search_time, 0.0f, 120.0f);
        c.memory_time = std::clamp(b.memory_time, 0.1f, 60.0f);
        c.patrol_radius = std::clamp(b.patrol_radius, 0.5f, 200.0f);
        c.patrol_style = b.patrol_mode == AiPatrolMode::Path    ? gameplay::AiPatrolStyle::Path
                         : b.patrol_mode == AiPatrolMode::Stand ? gameplay::AiPatrolStyle::Stand
                                                                : gameplay::AiPatrolStyle::Wander;
        c.patrol_points.clear();
        for (const Vec3& off : b.patrol_points) {
            Vec3 p = origin + off;
            p.y = complex_ground_height_at(p.x, p.z, p.y + 1.0f);
            c.patrol_points.push_back(p);
        }
        if (c.patrol_style == gameplay::AiPatrolStyle::Path && c.patrol_points.empty()) {
            c.patrol_style = gameplay::AiPatrolStyle::Wander; // a path with no points: wander instead of freezing
        }
        c.patrol_loop = b.patrol_loop;
        c.patrol_wait = c.patrol_style == gameplay::AiPatrolStyle::Path ? std::clamp(b.patrol_wait, 0.0f, 60.0f) : -1.0f;
        c.flee_enabled = b.flee;
        c.flee_health = std::clamp(b.flee_health, 0.02f, 0.98f);
        c.flee_distance = std::max(12.0f, c.vision_range * 0.65f);
    }

    // Phase G: AI events reach the graph of the Enemy Guard that spawned the pawn (graph-driven actors only).
    void ai_owner_event(const AiNpc& n, gameplay::actor::ActorEvent ev, std::string_view tag = {}, f32 value = 0.0f) {
        if (n.owner_guid == 0u) return;
        raise_actor_event(find_entity_by_guid(n.owner_guid), ev, tag, value);
    }
    void ai_report_state_change(AiNpc& n, const Vec3& target_feet) {
        const gameplay::AiState now = n.brain.state();
        if (now == n.last_state) return;
        const gameplay::AiState was = n.last_state;
        n.last_state = now;
        using gameplay::actor::ActorEvent;
        const Vec3 d = target_feet - n.sys.state.feet_pos;
        const f32 dist = std::hypot(d.x, d.z);
        ai_owner_event(n, ActorEvent::OnStateEnter, gameplay::to_string(now), dist);
        if (now == gameplay::AiState::Combat && was != gameplay::AiState::Flee) ai_owner_event(n, ActorEvent::OnSpotted, "player", dist);
        if (now == gameplay::AiState::Investigate) ai_owner_event(n, ActorEvent::OnAlert, "noise", dist);
        if (now == gameplay::AiState::Dead) ai_owner_event(n, ActorEvent::OnDeath, "pawn");
    }

    // Wireless alarm from Security Turret / Trigger / Event Wiring: alerts all nearby AI pawns!
    int ai_alert_near(const Vec3& alarm_pos, const Vec3& threat_pos, f32 radius = 38.0f) {
        int count = 0;
        const f32 r2 = radius * radius;
        for (auto& np : ai_npcs_) {
            if (!np || !np->brain.alive()) continue;
            const Vec3 d = np->sys.state.feet_pos - alarm_pos;
            if (d.x * d.x + d.y * d.y + d.z * d.z <= r2) {
                np->brain.alert_to(threat_pos);
                ++count;
            }
        }
        return count;
    }

    // Spawns one AI pawn 14..24 m in front of `feet` (along `yaw`), facing back towards it.
    bool ai_spawn(renderer::WorldRenderer& world, const Vec3& feet, f32 yaw) {
        const u32 seed = 0x51EDu + static_cast<u32>(ai_spawn_counter_) * 2654435761u;
        const f32 side = ((seed >> 7u) % 2u == 0u ? 1.0f : -1.0f) * (2.0f + static_cast<f32>((seed >> 9u) % 50u) * 0.1f);
        const f32 dist = 14.0f + static_cast<f32>((seed >> 3u) % 100u) * 0.1f;
        const Vec3 fwd{std::cos(yaw), 0.0f, std::sin(yaw)};
        const Vec3 right{-fwd.z, 0.0f, fwd.x};
        const Vec3 pos = feet + fwd * dist + right * side;
        const f32 face_yaw = std::atan2(feet.z - pos.z, feet.x - pos.x);
        return ai_spawn_at(world, pos, face_yaw, false);
    }

    void ai_clear() {
        for (auto& n : ai_npcs_) {
            ai_end_ragdoll(*n);
            if (!n->meshes.empty() && ai_mesh_pool_.size() < kMaxAiPawns) {
                ai_mesh_pool_.push_back(AiMeshPoolEntry{n->tmpl, std::move(n->meshes)});
            }
        }
        ai_npcs_.clear();
    }

    // One tick for every AI pawn. `player_fired` = the player shot this frame (noise). Shots the AI fired are
    // appended to `shots` for the game to resolve.
    void ai_tick(f32 dt, renderer::WorldRenderer& world, const gameplay::PawnSystem& player, bool player_fired,
                 const gameplay::PawnWorldQuery& pwq, const gameplay::AiWorldQuery& awq, const Vec3& cam_pos,
                 std::vector<gameplay::AiShot>& shots) {
        NOVA_CPU_SCOPE("ai");
        if (ai_npcs_.empty()) return;
        gameplay::AiTargetInfo tgt;
        tgt.feet = player.state.feet_pos;
        tgt.velocity = player.state.velocity;
        tgt.alive = player.state.health > 0.0f;
        tgt.fired_this_tick = player_fired;
        // Gather live Smart Actor Tactical Cover slots once per frame (GTA / Uncharted Smart Objects!)
        const std::vector<Vec3> cover_pts = smart_actor_cover_points();
        for (auto& np : ai_npcs_) {
            AiNpc& n = *np;
            // Knocked down by an actor rule (StartRagdoll): the body is physics, the brain waits.
            if (n.knock_t >= 0.0f) {
                if (!n.brain.alive()) {
                    n.knock_t = -1.0f; // killed while down: the normal corpse path takes over
                } else {
                    n.knock_t += dt;
                    if (n.ragdoll) ai_step_ragdoll(n, dt, world);
                    if (!n.ragdoll || (n.knock_recover > 0.0f && n.knock_t >= n.knock_recover)) ai_recover_knockdown(n);
                    else continue;
                }
            }
            gameplay::PawnInputState in{};
            const usize prev_shots = shots.size();
            n.brain.think(dt, n.sys, tgt, awq, in, shots);
            ai_report_state_change(n, tgt.feet);
            // Melee-only characters (ASHFALL Soldiers, Warlord, Naga): rush into melee range & swing instead of shooting!
            if (n.sys.has_melee_combat() && n.brain.alive() && n.brain.state() != gameplay::AiState::Flee) {
                shots.resize(prev_shots);
                n.melee_cd = std::max(0.0f, n.melee_cd - dt);
                const Vec3 to_pl = tgt.feet - n.sys.state.feet_pos;
                const f32 dist_pl = std::hypot(to_pl.x, to_pl.z);
                if (tgt.alive && dist_pl < 26.0f) {
                    if (n.brain.state() != gameplay::AiState::Combat) n.brain.alert_to(tgt.feet);
                    const f32 desired_yaw = std::atan2(to_pl.z, to_pl.x);
                    n.sys.state.look_yaw = desired_yaw;
                    n.sys.state.body_yaw = desired_yaw;
                    if (dist_pl > 2.15f) {
                        in.move_axis = {0.0f, 1.0f};
                        in.sprint_held = dist_pl > 4.8f;
                    } else {
                        in.move_axis = {0.0f, 0.0f};
                        in.sprint_held = false;
                    }
                    if (dist_pl <= 2.85f && n.melee_cd <= 0.0f) {
                        const bool heavy_swing = ((++n.melee_combo % 3u) == 0u) &&
                            n.sys.animator.slot_bindings()[static_cast<usize>(gameplay::AnimSlot::Custom0)].clip_index >= 0;
                        n.sys.animator.trigger_slot_override(
                            heavy_swing ? gameplay::AnimSlot::Custom0 : gameplay::AnimSlot::Melee, 0.10f, 1.0f);
                        n.melee_cd = heavy_swing ? 1.55f : 1.15f;
                        gameplay::AiShot strike{};
                        strike.origin = n.sys.state.feet_pos + Vec3{0.0f, 1.25f, 0.0f};
                        const Vec3 target_chest = tgt.feet + Vec3{0.0f, 1.15f, 0.0f};
                        const Vec3 sv = target_chest - strike.origin;
                        const f32 sl = std::max(math::length(sv), 1e-4f);
                        strike.direction = sv * (1.0f / sl);
                        strike.range = 3.25f;
                        strike.damage = heavy_swing ? 22.0f : 13.0f;
                        shots.push_back(strike);
                    }
                }
            }
            // Tactical Cover Seeking: when in Combat or reloading, pull toward the shielded side of a nearby Tactical Cover Barrier!
            if (n.brain.alive() && !cover_pts.empty() && n.brain.state() == gameplay::AiState::Combat) {
                const Vec3 ai_p = n.sys.state.feet_pos;
                const Vec3 pl_p = tgt.feet;
                const f32 d_ai_pl = std::hypot(pl_p.x - ai_p.x, pl_p.z - ai_p.z);
                f32 best_score = 1e9f;
                Vec3 best_cov{};
                bool has_cov = false;
                for (const Vec3& cp : cover_pts) {
                    const f32 d_to_c = std::hypot(cp.x - ai_p.x, cp.z - ai_p.z);
                    if (d_to_c > 14.0f) continue;
                    // Prefer cover slot that is slightly farther from player than the barrier center (shielded side)
                    const f32 d_c_pl = std::hypot(pl_p.x - cp.x, pl_p.z - cp.z);
                    if (d_c_pl < 3.2f) continue;
                    const f32 score = d_to_c + std::abs(d_c_pl - std::clamp(d_ai_pl, 6.0f, 16.0f)) * 0.35f;
                    if (score < best_score) { best_score = score; best_cov = cp; has_cov = true; }
                }
                if (has_cov) {
                    const f32 dx = best_cov.x - ai_p.x;
                    const f32 dz = best_cov.z - ai_p.z;
                    const f32 dist_c = std::hypot(dx, dz);
                    if (dist_c > 0.75f && (n.brain.reloading() || n.brain.health() < 75.0f || dist_c < 6.5f)) {
                        const f32 ly = n.sys.state.look_yaw;
                        const Vec2 fwd2{std::cos(ly), std::sin(ly)};
                        const Vec2 rgt2{-fwd2.y, fwd2.x};
                        const Vec2 to_c{dx / dist_c, dz / dist_c};
                        const f32 w = n.brain.reloading() ? 0.90f : 0.55f;
                        in.move_axis.y = std::clamp(in.move_axis.y * (1.0f - w) + (to_c.x * fwd2.x + to_c.y * fwd2.y) * w, -1.0f, 1.0f);
                        in.move_axis.x = std::clamp(in.move_axis.x * (1.0f - w) + (to_c.x * rgt2.x + to_c.y * rgt2.y) * w, -1.0f, 1.0f);
                        if (n.brain.reloading()) in.sprint_held = true;
                    } else if (dist_c <= 0.95f && n.brain.reloading() && n.sys.state.stance != gameplay::LocomotionStance::Crouching) {
                        in.crouch_pressed = true;
                    }
                }
            }
            if (!n.brain.alive()) {
                // Corpse stays for 12 s, then the pawn respawns at its home and patrols again.
                if (n.brain.time_dead() > 12.0f) {
                    ai_end_ragdoll(n);
                    n.brain.respawn(n.sys, n.brain.home(), n.brain.home_yaw());
                    continue;
                }
                if (n.ragdoll) {
                    ai_step_ragdoll(n, dt, world);
                    continue;
                }
                if (n.brain.time_dead() > 0.6f) continue; // no physics available: frozen after the topple
            }
            n.sys.tick(dt, in, pwq);
            n.flinch = std::max(0.0f, n.flinch - dt);
            // CPU skinning: every frame up close, every 3rd frame beyond 30 m
            const Vec3 d = n.sys.state.feet_pos - cam_pos;
            const bool close_to_cam = (d.x * d.x + d.z * d.z) < 900.0f;
            if (close_to_cam || (n.frame++ % 3u) == 0u) {
                if (n.sys.animator.evaluate_skinning(n.skin, false)) {
                    const usize cnt = std::min(n.meshes.size(), n.skin.size());
                    for (usize i = 0; i < cnt; ++i) {
                        if (n.meshes[i].id != 0 && !n.skin[i].empty()) world.update_vertices(n.meshes[i], n.skin[i]);
                    }
                }
            }
        }
    }

    // Body + pistol draws. Dead pawns topple backwards around their feet.
    void ai_push_draws(std::vector<renderer::WorldDrawItem>& out) const {
        for (const auto& np : ai_npcs_) {
            const AiNpc& n = *np;
            const f32 yaw = n.sys.state.body_yaw;
            const f32 rot = std::atan2(std::cos(yaw), std::sin(yaw));
            Mat4 xf = math::translate(n.sys.state.feet_pos) * math::rotate({0.0f, 1.0f, 0.0f}, rot);
            if (n.ragdoll) {
                const f32 rr = std::atan2(std::cos(n.rag_yaw), std::sin(n.rag_yaw));
                xf = math::translate(n.rag_feet) * math::rotate({0.0f, 1.0f, 0.0f}, rr);
            } else if (!n.brain.alive()) {
                const f32 u = std::clamp(n.brain.time_dead() / 0.6f, 0.0f, 1.0f);
                const f32 fall = u * u * 1.45f; // ~83 deg, accelerating
                xf = xf * math::translate({0.0f, 0.12f * u, 0.0f}) * math::rotate({1.0f, 0.0f, 0.0f}, -fall);
            }
            for (usize i = 0; i < n.meshes.size(); ++i) {
                if (n.meshes[i].id == 0) continue;
                renderer::WorldDrawItem di;
                di.mesh = n.meshes[i];
                const i32 mi = n.sys.animator.model().primitives[i].material;
                di.material = (mi >= 0 && static_cast<usize>(mi) < n.tmpl->mats.size()) ? n.tmpl->mats[static_cast<usize>(mi)]
                                                                                    : renderer::MaterialId{};
                di.transform = xf;
                di.casts_shadow = true;
                out.push_back(std::move(di));
            }
            if (!n.tmpl || n.tmpl->weapon_parts.empty()) continue;
            if (!n.brain.alive()) {
                // The pistol it dropped, simulated as a rigid body
                if (const auto* gb = n.dropped_gun != physics::kInvalidBody ? rigid_world_.get_body(n.dropped_gun) : nullptr) {
                    Vec3 gp;
                    math::Quat gq;
                    rigid_world_.get_interpolated_transform(n.dropped_gun, gp, gq);
                    (void)gb;
                    const Mat4 gm = math::compose(gp, gq, {1.0f, 1.0f, 1.0f}) * math::translate(ai_gun_center_offset_ * -1.0f);
                    for (const AiWeaponPart& part : n.tmpl->weapon_parts) {
                        if (part.mesh.id == 0) continue;
                        renderer::WorldDrawItem di;
                        di.mesh = part.mesh;
                        di.material = part.material;
                        di.transform = gm * part.local;
                        di.casts_shadow = true;
                        out.push_back(std::move(di));
                    }
                }
                continue;
            }
            const gameplay::PawnSocket* sock =
                n.sys.animator.find_socket((n.sys.animator.is_armed() || n.sys.has_melee_combat()) ? "WeaponR" : "HolsterR");
            if (!sock || sock->resolved_node < 0) continue;
            for (const AiWeaponPart& part : n.tmpl->weapon_parts) {
                if (part.mesh.id == 0) continue;
                renderer::WorldDrawItem di;
                di.mesh = part.mesh;
                di.material = part.material;
                di.transform = xf * sock->world_transform * part.local;
                di.casts_shadow = true;
                out.push_back(std::move(di));
            }
        }
    }

    // Ray vs the alive AI pawns (body capsule + head sphere). Returns the nearest hit closer than max_t.
    bool ai_raycast(const Vec3& o, const Vec3& d, f32 max_t, f32& t_out, int& idx_out, bool& head_out) const {
        bool any = false;
        t_out = max_t;
        for (usize i = 0; i < ai_npcs_.size(); ++i) {
            const AiNpc& n = *ai_npcs_[i];
            if (!n.brain.alive()) continue;
            const Vec3 f = n.sys.state.feet_pos;
            f32 t = 0.0f;
            if (ray_sphere(o, d, f + Vec3{0.0f, 1.63f, 0.0f}, 0.14f, t) && t < t_out) {
                t_out = t; idx_out = static_cast<int>(i); head_out = true; any = true;
            }
            if (ray_capsule(o, d, f + Vec3{0.0f, 0.30f, 0.0f}, f + Vec3{0.0f, 1.42f, 0.0f}, 0.30f, t) && t < t_out) {
                t_out = t; idx_out = static_cast<int>(i); head_out = false; any = true;
            }
        }
        return any;
    }

    // Player bullet hit on AI `idx`. Returns true if it killed it.
    bool ai_apply_hit(int idx, bool head, const Vec3& shooter_pos, const Vec3& point, const Vec3& dir) {
        if (idx < 0 || static_cast<usize>(idx) >= ai_npcs_.size()) return false;
        AiNpc& n = *ai_npcs_[static_cast<usize>(idx)];
        const bool killed = n.brain.apply_damage(head ? 120.0f : 34.0f, shooter_pos);
        n.sys.state.health = n.brain.health();
        ai_owner_event(n, gameplay::actor::ActorEvent::OnDamaged, head ? "head" : "body", head ? 120.0f : 34.0f);
        n.flinch = 0.25f;
        // Physical muscle reaction where the bullet landed (head snaps, arm flies, knee buckles, torso folds)
        (void)n.sys.apply_hit(point, dir, killed ? 3.0f : (head ? 2.4f : 1.6f));
        if (killed) ai_start_ragdoll(n, point, dir, head);
        if (killed) toast(head ? "Smart AI down (headshot)" : "Smart AI down");
        return killed;
    }

    // Warden Melee Arc Sweep: hits all alive AI pawns inside [range_m] and [half_angle_deg] forward cone.
    int ai_apply_melee_arc(const Vec3& player_feet, const Vec3& player_fwd, f32 range_m, f32 half_angle_deg,
                           f32 damage, bool heavy, std::vector<Vec3>& out_hit_pts) {
        const f32 min_cos = std::cos(math::radians(half_angle_deg));
        Vec2 fwd2{player_fwd.x, player_fwd.z};
        const f32 fl = std::hypot(fwd2.x, fwd2.y);
        if (fl > 1e-4f) { fwd2.x /= fl; fwd2.y /= fl; }
        int hit_count = 0;
        for (usize i = 0; i < ai_npcs_.size(); ++i) {
            AiNpc& n = *ai_npcs_[i];
            if (!n.brain.alive()) continue;
            const Vec3 d = n.sys.state.feet_pos - player_feet;
            const f32 dist = std::hypot(d.x, d.z);
            if (dist > range_m || std::abs(d.y) > 2.4f) continue;
            if (dist > 0.35f) {
                const f32 cs = (d.x * fwd2.x + d.z * fwd2.y) / dist;
                if (cs < min_cos) continue;
            }
            const Vec3 hit_pt = n.sys.state.feet_pos + Vec3{0.0f, 1.25f, 0.0f};
            const Vec3 push_dir = dist > 1e-3f ? Vec3{d.x / dist, 0.15f, d.z / dist} : Vec3{fwd2.x, 0.15f, fwd2.y};
            const bool killed = n.brain.apply_damage(damage, player_feet);
            n.sys.state.health = n.brain.health();
            ai_owner_event(n, gameplay::actor::ActorEvent::OnDamaged, "melee", damage);
            n.flinch = heavy ? 0.42f : 0.28f;
            if (!killed && n.sys.animator.slot_bindings()[static_cast<usize>(gameplay::AnimSlot::Custom2)].clip_index >= 0) {
                n.sys.animator.trigger_slot_override(gameplay::AnimSlot::Custom2, 0.06f, 1.0f);
            }
            (void)n.sys.apply_hit(hit_pt, push_dir, killed ? 4.2f : (heavy ? 3.2f : 1.9f));
            if (killed) ai_start_ragdoll(n, hit_pt, push_dir, heavy);
            out_hit_pts.push_back(hit_pt);
            ++hit_count;
        }
        return hit_count;
    }

    // ---- Player death: limp Jolt ragdoll with the killing shot's push, then the physical get-up blend
    [[nodiscard]] bool player_dead() const noexcept { return player_dead_t_ >= 0.0f; }
    void reset_player_death() {
        player_dead_t_ = -1.0f;
        pawn_sys_.state.health = pawn_sys_.state.max_health;
    }
    void player_killed(renderer::WorldRenderer& world, const Vec3& shot_dir) {
        if (player_dead()) return;
        if (start_player_death_ragdoll(world, pawn_sys_.state.feet_pos, pawn_sys_.state.body_yaw, pawn_sys_.state.velocity)) {
            const Vec3 d = math::normalize(Vec3{shot_dir.x, 0.15f, shot_dir.z});
            pawn_ragdoll_->apply_impulse_center(physics::RagdollPart::Chest, d * 55.0f);
        }
        player_dead_t_ = 0.0f;
        pawn_sys_.state.health = 0.0f;
        // Phase H.1: a death costs a life; none left -> Game Over (the end screen waits for Retry).
        if (game_flow_.player_died() == nova::world::DeathOutcome::GameOver) {
            play_mouse_captured = false;
            return;
        }
        const std::string lives_txt = game_flow_.lives_limited()
                                          ? std::format(" ({} lives left)", game_flow_.lives_left())
                                          : std::string();
        toast(std::format("You were killed - {} in {:.0f} s{}",
                          game_flow_.checkpoint().valid ? "back at the checkpoint" : "getting up",
                          game_flow_.rules.respawn_delay, lives_txt));
    }
    void tick_player_death(f32 dt, renderer::WorldRenderer& /*world*/) {
        if (!player_dead()) return;
        pawn_sys_.state.health = 0.0f; // AI ignores a dead target
        if (!game_flow_.playing()) return; // Game Over (or paused): stay down
        player_dead_t_ += dt;
        if (player_dead_t_ < std::max(game_flow_.rules.respawn_delay, 0.1f)) return;
        if (game_flow_.checkpoint().valid) { // Phase H.1: a fresh spawn at the last checkpoint
            game_respawn_at(game_flow_.checkpoint().pos, game_flow_.checkpoint().yaw);
            return;
        }
        recover_player_from_ragdoll();
        pawn_sys_.state.health = pawn_sys_.state.max_health;
        player_dead_t_ = -1.0f;
    }

    // Ray vs a standing pawn capsule (used for AI bullets against the player).
    [[nodiscard]] static bool ray_hits_pawn(const Vec3& o, const Vec3& d, const Vec3& feet, f32 max_t, f32& t) {
        f32 th = 0.0f, tb = 0.0f;
        const bool h = ray_sphere(o, d, feet + Vec3{0.0f, 1.63f, 0.0f}, 0.15f, th) && th < max_t;
        const bool b = ray_capsule(o, d, feet + Vec3{0.0f, 0.30f, 0.0f}, feet + Vec3{0.0f, 1.42f, 0.0f}, 0.32f, tb) && tb < max_t;
        if (!h && !b) return false;
        t = h && b ? std::min(th, tb) : (h ? th : tb);
        return true;
    }

private:
    static bool ray_sphere(const Vec3& o, const Vec3& d, const Vec3& c, f32 r, f32& t) {
        const Vec3 oc = o - c;
        const f32 b = math::dot(oc, d);
        const f32 cc = math::dot(oc, oc) - r * r;
        const f32 disc = b * b - cc;
        if (disc < 0.0f) return false;
        const f32 s = std::sqrt(disc);
        t = -b - s;
        if (t < 0.0f) t = -b + s;
        return t >= 0.0f;
    }
    // Exact analytic ray vs capsule (finite cylinder + two hemisphere caps). Accurate even for steep rooftop shots!
    static bool ray_capsule(const Vec3& o, const Vec3& d, const Vec3& a, const Vec3& b, f32 r, f32& t) {
        const Vec3 ba = b - a;
        const f32 baba = math::dot(ba, ba);
        if (baba < 1e-8f) return ray_sphere(o, d, a, r, t);
        const Vec3 oa = o - a;
        const f32 bard = math::dot(ba, d);
        const f32 baoa = math::dot(ba, oa);
        const f32 rdoa = math::dot(d, oa);
        const f32 oaoa = math::dot(oa, oa);
        f32 best = 1e30f;
        bool hit = false;
        // 1. Finite cylinder body
        const f32 qa = baba - bard * bard;
        const f32 qb = baba * rdoa - baoa * bard;
        const f32 qc = baba * oaoa - baoa * baoa - r * r * baba;
        const f32 disc = qb * qb - qa * qc;
        if (qa > 1e-7f && disc >= 0.0f) {
            const f32 tc = (-qb - std::sqrt(disc)) / qa;
            if (tc >= 0.0f) {
                const f32 y = baoa + tc * bard;
                if (y >= 0.0f && y <= baba) {
                    best = tc;
                    hit = true;
                }
            }
        }
        // 2. End-cap spheres (handles steep / nearly-parallel rays cleanly)
        f32 ta = 0.0f, tb = 0.0f;
        if (ray_sphere(o, d, a, r, ta) && ta < best) { best = ta; hit = true; }
        if (ray_sphere(o, d, b, r, tb) && tb < best) { best = tb; hit = true; }
        if (hit) t = best;
        return hit;
    }

    // Killing shot: hand the body to Jolt. Starts from the exact animated pose and velocity, the bullet's
    // impulse goes into the part it hit, and the muscles keep ~40% for a moment (the body still tries to hold
    // its pose / stagger) before fading to a limp ragdoll. The pistol leaves the hand as a rigid body.
    void ai_start_ragdoll(AiNpc& n, const Vec3& point, const Vec3& dir, bool head, bool drop_gun = true) {
        if (!n.sys.animator.has_character()) return;
        const f32 yaw = n.sys.state.body_yaw;
        physics::RagdollCreateDesc desc{};
        desc.root_feet_pos = n.sys.state.feet_pos;
        desc.root_rotation = math::axis_angle({0.0f, 1.0f, 0.0f}, std::atan2(std::cos(yaw), std::sin(yaw)));
        desc.height_m = n.sys.animator.target_height();
        desc.total_mass_kg = 78.0f;
        desc.muscle_strength = 0.40f;
        desc.has_custom_rest = true;
        n.sys.animator.extract_ragdoll_rest_positions(desc.rest_part_pos);
        n.ragdoll = rigid_world_.create_active_ragdoll(desc);
        if (!n.ragdoll || !n.ragdoll->valid()) {
            n.ragdoll.reset();
            return; // fallback: scripted topple
        }
        n.sys.animator.extract_ragdoll_world_poses(n.sys.state.feet_pos, yaw, n.rag_target_pos, n.rag_target_rot);
        std::array<physics::RagdollPartPose, physics::kRagdollPartCount> poses{};
        for (usize i = 0; i < physics::kRagdollPartCount; ++i) poses[i] = {n.rag_target_pos[i], n.rag_target_rot[i]};
        n.ragdoll->set_pose(poses, n.sys.state.velocity);
        n.rag_filtered = poses;
        n.rag_feet = n.sys.state.feet_pos;
        n.rag_yaw = yaw;
        n.rag_muscle = 0.40f;
        // Bullet impulse into the nearest part (head shots snap harder)
        usize best = static_cast<usize>(physics::RagdollPart::Chest);
        f32 bd = 1e30f;
        for (usize i = 0; i < physics::kRagdollPartCount; ++i) {
            const Vec3 dd = poses[i].position - point;
            const f32 d2 = math::dot(dd, dd);
            if (d2 < bd) { bd = d2; best = i; }
        }
        const Vec3 imp = math::normalize(Vec3{dir.x, dir.y * 0.4f, dir.z}) * (head ? 42.0f : 60.0f);
        n.ragdoll->apply_impulse(static_cast<physics::RagdollPart>(best), imp, point);
        // Drop the pistol: a light rigid box at the hand, inheriting the body's velocity + a little toss
        if (drop_gun && n.tmpl && !n.tmpl->weapon_parts.empty() && n.sys.animator.is_armed()) {
            if (const gameplay::PawnSocket* s = n.sys.animator.find_socket("WeaponR"); s && s->resolved_node >= 0) {
                const Mat4 xf = math::translate(n.sys.state.feet_pos) *
                                math::rotate({0.0f, 1.0f, 0.0f}, std::atan2(std::cos(yaw), std::sin(yaw))) * s->world_transform;
                f32 sc = 1.0f;
                Mat4 rot_only = xf;
                for (int c = 0; c < 3; ++c) {
                    const Vec3 col{xf.m[c][0], xf.m[c][1], xf.m[c][2]};
                    sc = math::length(col);
                    for (int r = 0; r < 3; ++r) rot_only.m[c][r] = sc > 1e-6f ? xf.m[c][r] / sc : 0.0f;
                    rot_only.m[3][c] = 0.0f;
                }
                physics::RigidBodyDesc gd{};
                gd.type = physics::BodyType::Dynamic;
                gd.shape = physics::CollisionShape::make_box({0.016f, 0.07f, 0.10f});
                gd.material = physics::material_from_preset(physics::PhysicsMaterialPreset::Steel);
                gd.mass = 0.75f;
                gd.rotation = math::normalize(math::to_quat(rot_only));
                gd.position = math::transform_point(xf, ai_gun_center_offset_);
                gd.linear_velocity = n.sys.state.velocity + Vec3{dir.x * 1.5f, 1.2f, dir.z * 1.5f};
                gd.angular_velocity = {3.0f, 1.0f, -2.0f};
                n.dropped_gun = rigid_world_.create_body(gd);
            }
        }
    }

    void ai_step_ragdoll(AiNpc& n, f32 dt, renderer::WorldRenderer& world) {
        if (!n.ragdoll || !n.ragdoll->valid()) return;
        // Dying reflex: muscles pull toward the last living pose, fading out over ~0.9 s
        if (n.rag_muscle > 0.02f) {
            n.rag_muscle = std::max(0.0f, n.rag_muscle - dt * 0.45f);
            n.ragdoll->set_muscle_strength(n.rag_muscle);
            std::array<physics::RagdollPartPose, physics::kRagdollPartCount> tp{};
            for (usize i = 0; i < physics::kRagdollPartCount; ++i) tp[i] = {n.rag_target_pos[i], n.rag_target_rot[i]};
            n.ragdoll->drive_to_pose(tp);
        } else if (n.ragdoll->muscle_strength() > 0.0f) {
            n.ragdoll->set_muscle_strength(0.0f);
        }
        std::array<physics::RagdollPartPose, physics::kRagdollPartCount> sim{};
        n.ragdoll->get_pose(sim);
        // Smooth between fixed physics steps (no 60 Hz judder at high frame rates)
        const f32 a = 1.0f - std::exp(-38.0f * dt);
        for (usize i = 0; i < physics::kRagdollPartCount; ++i) {
            n.rag_filtered[i].position = math::lerp(n.rag_filtered[i].position, sim[i].position, a);
            n.rag_filtered[i].rotation = math::nlerp(n.rag_filtered[i].rotation, sim[i].rotation, a);
        }
        std::array<Vec3, physics::kRagdollPartCount> rp{};
        std::array<math::Quat, physics::kRagdollPartCount> rq{};
        for (usize i = 0; i < physics::kRagdollPartCount; ++i) {
            rp[i] = n.rag_filtered[i].position;
            rq[i] = n.rag_filtered[i].rotation;
        }
        n.sys.animator.apply_ragdoll_world_poses(n.rag_feet, n.rag_yaw, rp, rq);
        if (n.sys.animator.evaluate_skinning(n.skin, false)) {
            const usize cnt = std::min(n.meshes.size(), n.skin.size());
            for (usize i = 0; i < cnt; ++i) {
                if (n.meshes[i].id != 0 && !n.skin[i].empty()) world.update_vertices(n.meshes[i], n.skin[i]);
            }
        }
    }

    // Pawns spawned by the Smart Actor `owner` (Enemy Guard), alive only.
    template <typename Fn>
    int ai_for_owned(u64 owner, Fn&& fn) {
        int n_hit = 0;
        if (owner == 0u) return 0;
        for (auto& np : ai_npcs_) {
            if (!np || np->owner_guid != owner || !np->brain.alive()) continue;
            fn(*np);
            ++n_hit;
        }
        return n_hit;
    }

    // StartRagdoll from an actor rule: an alive knock-down (keeps its pistol), muscles fade like a fall.
    // recover_sec > 0 gets up by itself after that long; 0 waits for RecoverRagdoll.
    void ai_knock_down(AiNpc& n, const Vec3& push_dir, f32 muscle, f32 recover_sec) {
        if (n.knock_t >= 0.0f) return;
        const Vec3 chest = n.sys.state.feet_pos + Vec3{0.0f, 1.25f, 0.0f};
        ai_start_ragdoll(n, chest, push_dir, false, false);
        if (!n.ragdoll) return; // no physics character: stays up
        n.rag_muscle = std::clamp(muscle, 0.0f, 1.0f);
        n.ragdoll->set_muscle_strength(n.rag_muscle);
        n.knock_t = 0.0f;
        n.knock_recover = std::max(0.0f, recover_sec);
    }

    // Gets a knocked-down pawn back on its feet where its hips landed (snap get-up), health kept.
    void ai_recover_knockdown(AiNpc& n) {
        if (n.knock_t < 0.0f) return;
        Vec3 feet = n.rag_feet;
        f32 yaw = n.rag_yaw;
        if (n.ragdoll && n.ragdoll->valid()) {
            const Vec3 hips = n.rag_filtered[static_cast<usize>(physics::RagdollPart::Hips)].position;
            feet = {hips.x, hips.y, hips.z};
        }
        feet.y = complex_ground_height_at(feet.x, feet.z, feet.y + 1.0f);
        ai_end_ragdoll(n);
        const f32 hp = n.sys.state.health;
        n.sys.begin_play(feet, yaw);
        n.sys.state.health = hp;
        n.knock_t = -1.0f;
        n.knock_recover = 0.0f;
    }

    void ai_end_ragdoll(AiNpc& n) {
        if (n.ragdoll) n.ragdoll.reset();
        if (n.dropped_gun != physics::kInvalidBody) {
            if (rigid_world_.get_body(n.dropped_gun)) (void)rigid_world_.destroy_body(n.dropped_gun);
            n.dropped_gun = physics::kInvalidBody;
        }
    }

    std::vector<std::unique_ptr<AiNpc>> ai_npcs_{};
    struct AiMeshPoolEntry {
        const AiTemplate* tmpl = nullptr;
        std::vector<renderer::MeshId> meshes{};
    };
    std::vector<AiMeshPoolEntry> ai_mesh_pool_{}; // reused dynamic GPU buffers (zero VRAM leak)
    Vec3 ai_gun_center_offset_{0.0f, 0.035f, 0.055f}; // centre of the pistol's box in gun space (origin = grip)
    std::map<std::string, std::unique_ptr<AiTemplate>> ai_templates_{}; // key: pawn asset ("" = default pack)
    std::set<std::string> ai_template_failed_{};
    u32 ai_spawn_counter_ = 0;
    f32 player_dead_t_ = -1.0f;

public:
    // ============================================================================
    // NOVA 3D Multi-Floor NavMesh Baker (Buildings, Rooms, Doorways, Stairs)
    // ============================================================================
    bool bake_scene_navmesh(renderer::WorldRenderer& world, bool silent = false) {
        gameplay::NavMeshBuildInput in{};
        gameplay::NavMeshConfig cfg = navmesh_cfg_;
        cfg.cell_size = std::clamp(cfg.cell_size, 0.20f, 2.0f);
        cfg.cell_height = std::clamp(cfg.cell_height, 0.08f, 0.50f);
        cfg.agent_height = std::clamp(cfg.agent_height, 0.60f, 4.0f);
        cfg.agent_radius = std::clamp(cfg.agent_radius, 0.15f, 1.50f);
        cfg.max_climb = std::clamp(cfg.max_climb, 0.10f, 1.50f);
        cfg.max_slope_deg = std::clamp(cfg.max_slope_deg, 10.0f, 70.0f);
        cfg.max_grid_dim = std::clamp(cfg.max_grid_dim, 64u, 360u);

        // Auto-fit bounds around scene entities & active camera (minimum 96x96m arena)
        Vec3 bmin{last_cam_pos_.x - 48.0f, -6.0f, last_cam_pos_.z - 48.0f};
        Vec3 bmax{last_cam_pos_.x + 48.0f, 24.0f, last_cam_pos_.z + 48.0f};
        for (const auto& e : entities) {
            if (!e.visible || e.is_static_village) continue;
            if (e.kind == EntityKind::PointLight || e.kind == EntityKind::CineCamera || e.kind == EntityKind::Water) continue;
            const Vec3 c = e.world_center();
            const Vec3 he{
                std::max(0.25f, std::abs(e.half_extents.x * e.scale.x)),
                std::max(0.25f, std::abs(e.half_extents.y * e.scale.y)),
                std::max(0.25f, std::abs(e.half_extents.z * e.scale.z)),
            };
            bmin.x = std::min(bmin.x, c.x - he.x - 4.0f);
            bmin.y = std::min(bmin.y, c.y - he.y - 2.0f);
            bmin.z = std::min(bmin.z, c.z - he.z - 4.0f);
            bmax.x = std::max(bmax.x, c.x + he.x + 4.0f);
            bmax.y = std::max(bmax.y, c.y + he.y + 4.0f);
            bmax.z = std::max(bmax.z, c.z + he.z + 4.0f);
        }
        // Clamp max horizontal span to 180m so voxel resolution stays crisp through doorways
        const Vec3 center = (bmin + bmax) * 0.5f;
        cfg.bounds_min = {std::max(bmin.x, center.x - 90.0f), std::max(bmin.y, -16.0f), std::max(bmin.z, center.z - 90.0f)};
        cfg.bounds_max = {std::min(bmax.x, center.x + 90.0f), std::min(bmax.y,  48.0f), std::min(bmax.z, center.z + 90.0f)};

        in.ground_height_fn = [this](f32 x, f32 z) -> f32 { return ground_height_at(x, z); };

        // Rasterize exact triangle geometry for static meshes/Smart Buildings/stairs, and boxes for simpler obstacles
        for (const auto& e : entities) {
            if (!e.visible || !e.has_collider) continue;
            if (e.kind == EntityKind::PointLight || e.kind == EntityKind::CineCamera ||
                e.kind == EntityKind::Water || e.kind == EntityKind::Cloth || e.kind == EntityKind::PlayerPawn) {
                continue;
            }
            // Skip tiny movable physics props & doors so AI routes THROUGH openable doorways!
            if (e.phys.body_type == physics::BodyType::Dynamic) continue;
            if (e.smart->enabled && e.smart->role == SmartActorRole::InteractiveDoor) continue;

            const renderer::WorldRenderer::CollisionMeshProxy* proxy = nullptr;
            if (e.vgeo.valid()) proxy = world.vgeo_collision_proxy(e.vgeo);
            else if (e.mesh.id != 0u) proxy = world.mesh_collision_proxy(e.mesh);

            if (proxy && proxy->positions.size() >= 3u && proxy->indices.size() >= 3u) {
                const Mat4 xf = e.model_matrix();
                const u32 base_v = static_cast<u32>(in.vertices.size());
                in.vertices.reserve(in.vertices.size() + proxy->positions.size());
                for (const Vec3& lp : proxy->positions) {
                    in.vertices.push_back(math::transform_point(xf, lp));
                }
                in.indices.reserve(in.indices.size() + proxy->indices.size());
                for (u32 idx : proxy->indices) {
                    in.indices.push_back(base_v + idx);
                }
            } else if (!e.is_static_village) {
                const Vec3 he{
                    std::max(0.08f, std::abs(e.half_extents.x * e.scale.x)),
                    std::max(0.08f, std::abs(e.half_extents.y * e.scale.y)),
                    std::max(0.08f, std::abs(e.half_extents.z * e.scale.z)),
                };
                // Tall thin walls are non-walkable obstacles; wider low slabs/stairs are walkable on top
                const bool flat_top = (he.y <= 0.85f) || (std::min(he.x, he.z) >= 1.2f);
                in.boxes.push_back({e.world_center(), he, flat_top});
            }
        }

        const bool ok = navmesh_.build(in, cfg);
        const auto& st = navmesh_.stats();
        if (!silent) {
            if (ok) {
                toast(std::format("NavMesh baked: {} nodes | {} floor layers | {:.1f} ms",
                                  st.node_count, st.max_floor_layers, st.bake_ms));
            } else {
                toast("NavMesh bake produced 0 walkable cells");
            }
        }
        return ok;
    }

    [[nodiscard]] std::vector<Vec3> navmesh_find_path(renderer::WorldRenderer& world, const Vec3& start, const Vec3& goal) {
        if (!navmesh_.valid()) {
            (void)bake_scene_navmesh(world, true);
        }
        return navmesh_.find_path(start, goal);
    }

    [[nodiscard]] const gameplay::NavMesh& navmesh() const noexcept { return navmesh_; }
    [[nodiscard]] gameplay::NavMeshConfig& navmesh_config() noexcept { return navmesh_cfg_; }
    void reset_navmesh_config() noexcept {
        navmesh_cfg_ = gameplay::NavMeshConfig{};
        navmesh_cfg_.cell_size = 0.45f;
        navmesh_cfg_.cell_height = 0.15f;
        navmesh_cfg_.agent_height = 1.75f;
        navmesh_cfg_.agent_radius = 0.35f;
        navmesh_cfg_.max_climb = 0.55f;
        navmesh_cfg_.max_slope_deg = 46.0f;
        navmesh_cfg_.max_grid_dim = 260u;
    }

private:
    gameplay::NavMesh navmesh_{};
    gameplay::NavMeshConfig navmesh_cfg_{};
    bool show_navmesh_overlay_ = false;

public:
