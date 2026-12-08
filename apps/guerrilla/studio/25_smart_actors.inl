// =====================================================================================
//  NOVA PRISM Studio :: 25_smart_actors.inl
//  AAA Smart Actor & Prefab System (Unity Prefabs + Unreal Blueprint Actors + GTA/Uncharted Smart Objects)
//   - Lossless .nova.prefab.json save / load / multi-part hierarchy / live Apply & Revert sync
//   - Content Browser Drag & Drop with 3D Ghost Preview, Surface Snap, and Wheel Rotation
//   - Built-in Starter Pack: Explosive Barrel, Interactive Door [E], Tactical Cover, Security Turret
//   - Runtime Gameplay Engine: Bullet damage, TNT chain explosions, Doors, Cover Vault, Turret Scan
// =====================================================================================

// <windows.h> (mmsystem) defines PlaySound -> PlaySoundA, which breaks gameplay::actor::ActorCommand::PlaySound.
#ifdef PlaySound
#undef PlaySound
#endif

    // Dedicated Smart Actor GPU meshes & PBR materials (uploaded lazily on first spawn)
    renderer::MeshId m_smart_barrel_{};
    renderer::MaterialId mat_smart_barrel_{};
    renderer::MeshId m_smart_door_{};
    renderer::MaterialId mat_smart_door_{};
    renderer::MeshId m_smart_cover_{};
    renderer::MaterialId mat_smart_cover_{};
    renderer::MeshId m_smart_turret_{};
    renderer::MaterialId mat_smart_turret_{};
    renderer::MeshId m_smart_keypad_{};
    renderer::MaterialId mat_smart_keypad_{};
    renderer::MeshId m_smart_trigger_{};
    renderer::MaterialId mat_smart_trigger_{};
    renderer::MeshId m_smart_guard_{};
    renderer::MaterialId mat_smart_guard_{};
    renderer::MeshId m_smart_medkit_{};
    renderer::MaterialId mat_smart_medkit_{};
    renderer::MeshId m_smart_elevator_{};
    renderer::MaterialId mat_smart_elevator_{};

    u32 next_prefab_instance_id_ = 1u;
    f32 smart_drag_yaw_deg_ = 0.0f;
    bool smart_starters_seeded_ = false;
    bool sec_obj_smart_ = true;
    bool smart_role_picker_open_ = false;
    bool smart_wiring_open_ = false;
    bool smart_advanced_open_ = false;
    u64 comp_smart_guid_ = 0u;
    int smart_nearest_interact_idx_ = -1;
    bool smart_link_picking_active_ = false;
    int smart_link_sender_idx_ = -1;
    int smart_link_pick_slot_ = 0; // 0 = primary target, 1 = secondary target
    bool smart_guards_spawned_play_ = false;

    static const char* smart_role_label(SmartActorRole r) noexcept {
        switch (r) {
            case SmartActorRole::ExplosiveBarrel: return "Explosive Barrel";
            case SmartActorRole::InteractiveDoor: return "Interactive Door";
            case SmartActorRole::TacticalCover:   return "Tactical Cover";
            case SmartActorRole::SecurityTurret:  return "Security Turret";
            case SmartActorRole::KeypadSwitch:    return "Keypad Switch";
            case SmartActorRole::TriggerZone:     return "Trigger Zone";
            case SmartActorRole::EnemyGuard:       return "Enemy Guard";
            case SmartActorRole::MedkitPickup:     return "Medkit Pickup";
            case SmartActorRole::ElevatorPlatform: return "Elevator Lift";
            case SmartActorRole::CustomPrefab:     return "Custom Smart Actor";
            default:                              return "None";
        }
    }

    static const char* smart_link_action_label(SmartLinkAction a) noexcept {
        switch (a) {
            case SmartLinkAction::Toggle:        return "Toggle";
            case SmartLinkAction::UnlockAndOpen: return "Unlock & Open";
            case SmartLinkAction::LockAndClose:  return "Close & Lock";
            case SmartLinkAction::Detonate:      return "Detonate";
            case SmartLinkAction::ToggleLight:   return "Toggle Light";
            case SmartLinkAction::AlertAI:       return "Alert AI";
            case SmartLinkAction::SpawnAmbushAI: return "Spawn Ambush AI";
            default:                             return "Toggle";
        }
    }

    static void append_mesh_part(renderer::MeshData& dst, const renderer::MeshData& src, const Vec3& offset) {
        const u32 base = static_cast<u32>(dst.vertices.size());
        dst.vertices.reserve(dst.vertices.size() + src.vertices.size());
        for (auto v : src.vertices) {
            v.position = v.position + offset;
            dst.vertices.push_back(v);
        }
        dst.indices.reserve(dst.indices.size() + src.indices.size());
        for (u32 idx : src.indices) dst.indices.push_back(base + idx);
    }

    void ensure_smart_actor_assets(renderer::WorldRenderer& world) {
        if (m_smart_barrel_.id == 0u) {
            // Vivid industrial hazard drum with raised steel rolling hoops + top rim!
            renderer::MeshData md = make_pbr_cylinder(0.31f, 0.96f, 24);
            append_mesh_part(md, make_pbr_cylinder(0.335f, 0.055f, 24), {0.0f, 0.28f, 0.0f});
            append_mesh_part(md, make_pbr_cylinder(0.335f, 0.055f, 24), {0.0f, 0.64f, 0.0f});
            append_mesh_part(md, make_pbr_cylinder(0.328f, 0.035f, 24), {0.0f, 0.93f, 0.0f});
            m_smart_barrel_ = world.upload(md);
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.96f, 0.08f, 0.06f, 1.0f};
            m.metallic = 0.20f;
            m.roughness = 0.24f;
            mat_smart_barrel_ = world.add_material(m);
        }
        if (m_smart_door_.id == 0u) {
            // make_pbr_cube already pivots at bottom y = 0!
            // Hinge-pivoted architectural steel door: pivot sits cleanly on hinge edge (x = 0, y = 0)
            renderer::MeshData md{};
            append_mesh_part(md, make_pbr_cube(1.12f, 2.25f, 0.08f), {0.56f, 0.0f, 0.0f});
            // Top / bottom / left / right reinforcement trim bars (flush with slab)
            append_mesh_part(md, make_pbr_cube(1.12f, 0.10f, 0.11f), {0.56f, 2.15f, 0.0f});
            append_mesh_part(md, make_pbr_cube(1.12f, 0.10f, 0.11f), {0.56f, 0.0f,  0.0f});
            append_mesh_part(md, make_pbr_cube(0.08f, 2.25f, 0.11f), {0.04f, 0.0f,  0.0f});
            append_mesh_part(md, make_pbr_cube(0.08f, 2.25f, 0.11f), {1.08f, 0.0f,  0.0f});
            // Lever handles (front + back) + lock plate
            append_mesh_part(md, make_pbr_cube(0.16f, 0.035f, 0.035f), {0.92f, 1.02f,  0.085f});
            append_mesh_part(md, make_pbr_cube(0.16f, 0.035f, 0.035f), {0.92f, 1.02f, -0.085f});
            append_mesh_part(md, make_pbr_cube(0.05f, 0.18f,  0.12f),  {0.98f, 0.95f,  0.0f});
            m_smart_door_ = world.upload(md);
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.26f, 0.31f, 0.38f, 1.0f};
            m.metallic = 0.72f;
            m.roughness = 0.34f;
            mat_smart_door_ = world.add_material(m);
        }
        if (m_smart_cover_.id == 0u) {
            // Waist-high reinforced concrete Jersey tactical barrier (flush on y = 0!)
            renderer::MeshData md{};
            append_mesh_part(md, make_pbr_cube(2.20f, 0.28f, 0.68f), {0.0f, 0.0f,  0.0f}); // wide base foot
            append_mesh_part(md, make_pbr_cube(2.20f, 0.80f, 0.42f), {0.0f, 0.28f, 0.0f}); // upper wall
            m_smart_cover_ = world.upload(md);
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.54f, 0.56f, 0.58f, 1.0f};
            m.metallic = 0.05f;
            m.roughness = 0.78f;
            mat_smart_cover_ = world.add_material(m);
        }
        if (m_smart_turret_.id == 0u) {
            // Armored security sentry pedestal + head pod + sensor barrel (flush on y = 0!)
            renderer::MeshData md{};
            append_mesh_part(md, make_pbr_cube(0.46f, 0.14f, 0.46f), {0.0f, 0.0f,  0.0f});  // base mount
            append_mesh_part(md, make_pbr_cube(0.18f, 0.36f, 0.18f), {0.0f, 0.14f, 0.0f});  // neck column
            append_mesh_part(md, make_pbr_cube(0.42f, 0.28f, 0.54f), {0.0f, 0.50f, 0.0f});  // turret head
            append_mesh_part(md, make_pbr_cube(0.10f, 0.10f, 0.32f), {0.0f, 0.58f, -0.34f}); // barrel/lens
            m_smart_turret_ = world.upload(md);
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.16f, 0.19f, 0.24f, 1.0f};
            m.metallic = 0.86f;
            m.roughness = 0.24f;
            mat_smart_turret_ = world.add_material(m);
        }
        if (m_smart_keypad_.id == 0u) {
            renderer::MeshData md{};
            append_mesh_part(md, make_pbr_cube(0.12f, 0.96f, 0.12f), {0.0f, 0.0f,  0.0f}); // stand post
            append_mesh_part(md, make_pbr_cube(0.32f, 0.44f, 0.12f), {0.0f, 0.96f, 0.0f}); // keypad screen box
            m_smart_keypad_ = world.upload(md);
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.14f, 0.72f, 0.94f, 1.0f};
            m.metallic = 0.45f;
            m.roughness = 0.22f;
            mat_smart_keypad_ = world.add_material(m);
        }
        if (m_smart_trigger_.id == 0u) {
            m_smart_trigger_ = world.upload(make_pbr_cube(0.55f, 0.55f, 0.55f));
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.18f, 0.92f, 0.70f, 1.0f};
            m.metallic = 0.1f;
            m.roughness = 0.35f;
            mat_smart_trigger_ = world.add_material(m);
        }
        if (m_smart_guard_.id == 0u) {
            m_smart_guard_ = world.upload(make_pbr_cylinder(0.34f, 1.76f, 18));
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.92f, 0.44f, 0.14f, 1.0f};
            m.metallic = 0.22f;
            m.roughness = 0.42f;
            mat_smart_guard_ = world.add_material(m);
        }
        if (m_smart_medkit_.id == 0u) {
            renderer::MeshData md{};
            append_mesh_part(md, make_pbr_cube(0.46f, 0.18f, 0.34f), {0.0f, 0.22f, 0.0f});
            append_mesh_part(md, make_pbr_cube(0.22f, 0.035f, 0.07f), {0.0f, 0.40f, 0.0f}); // Cross bar X flush on top
            append_mesh_part(md, make_pbr_cube(0.07f, 0.035f, 0.22f), {0.0f, 0.40f, 0.0f}); // Cross bar Z flush on top
            m_smart_medkit_ = world.upload(md);
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.16f, 0.94f, 0.56f, 1.0f};
            m.metallic = 0.15f;
            m.roughness = 0.22f;
            mat_smart_medkit_ = world.add_material(m);
        }
        if (m_smart_elevator_.id == 0u) {
            // Industrial elevator platform: deck [0..0.18] + 4 corner bollards welded at y=0.18 + back & side safety rails!
            renderer::MeshData md{};
            append_mesh_part(md, make_pbr_cube(2.60f, 0.18f, 2.60f), {0.0f, 0.0f, 0.0f});
            append_mesh_part(md, make_pbr_cube(0.10f, 0.82f, 0.10f), {-1.20f, 0.18f, -1.20f});
            append_mesh_part(md, make_pbr_cube(0.10f, 0.82f, 0.10f), { 1.20f, 0.18f, -1.20f});
            append_mesh_part(md, make_pbr_cube(0.10f, 0.82f, 0.10f), {-1.20f, 0.18f,  1.20f});
            append_mesh_part(md, make_pbr_cube(0.10f, 0.82f, 0.10f), { 1.20f, 0.18f,  1.20f});
            // Safety handrails on back + left + right (front stays open for entry!)
            append_mesh_part(md, make_pbr_cube(2.40f, 0.06f, 0.06f), { 0.0f,  0.94f, -1.20f});
            append_mesh_part(md, make_pbr_cube(0.06f, 0.06f, 2.40f), {-1.20f, 0.94f,  0.0f});
            append_mesh_part(md, make_pbr_cube(0.06f, 0.06f, 2.40f), { 1.20f, 0.94f,  0.0f});
            m_smart_elevator_ = world.upload(md);
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.34f, 0.40f, 0.48f, 1.0f};
            m.metallic = 0.78f;
            m.roughness = 0.28f;
            mat_smart_elevator_ = world.add_material(m);
        }
    }

    [[nodiscard]] std::string infer_mesh_tag(const CraftEntity& e) const {
        if (!e.smart->mesh_tag.empty()) return e.smart->mesh_tag;
        if (e.mesh.id == m_smart_barrel_.id && m_smart_barrel_.id != 0u) return "smart_barrel";
        if (e.mesh.id == m_smart_door_.id && m_smart_door_.id != 0u) return "smart_door";
        if (e.mesh.id == m_smart_cover_.id && m_smart_cover_.id != 0u) return "smart_cover";
        if (e.mesh.id == m_smart_turret_.id && m_smart_turret_.id != 0u) return "smart_turret";
        if (e.mesh.id == m_smart_keypad_.id && m_smart_keypad_.id != 0u) return "smart_keypad";
        if (e.mesh.id == m_smart_trigger_.id && m_smart_trigger_.id != 0u) return "smart_trigger";
        if (e.mesh.id == m_smart_guard_.id && m_smart_guard_.id != 0u) return "smart_guard";
        if (e.mesh.id == m_smart_medkit_.id && m_smart_medkit_.id != 0u) return "smart_medkit";
        if (e.mesh.id == m_smart_elevator_.id && m_smart_elevator_.id != 0u) return "smart_elevator";
        if (e.mesh.id == m_crate_.id && m_crate_.id != 0u) return "crate";
        if (e.mesh.id == m_wall_blk_.id && m_wall_blk_.id != 0u) return "wall_blk";
        if (e.mesh.id == m_pillar_.id && m_pillar_.id != 0u) return "pillar";
        if (e.mesh.id == m_boulder_.id && m_boulder_.id != 0u) return "boulder";
        if (e.mesh.id == m_slab_.id && m_slab_.id != 0u) return "slab";
        if (e.mesh.id == m_moss_.id && m_moss_.id != 0u) return "moss";
        if (e.mesh.id == m_plaster_.id && m_plaster_.id != 0u) return "plaster";
        if (e.mesh.id == m_plane_.id && m_plane_.id != 0u) return "plane";
        if (e.mesh.id == m_test_sphere_.id && m_test_sphere_.id != 0u) return "sphere";
        if (e.mesh.id == m_light_.id && m_light_.id != 0u) return "light";
        if (e.mesh.id == m_cine_cam_.id && m_cine_cam_.id != 0u) return "cine_cam";
        if (e.mesh.id == m_player_pawn_.id && m_player_pawn_.id != 0u) return "player_pawn";
        if (!e.source_path.empty()) return "source";
        return "crate";
    }

    void assign_mesh_from_tag(CraftEntity& e, const std::string& tag, renderer::WorldRenderer& world) {
        ensure_smart_actor_assets(world);
        e.smart->mesh_tag = tag;
        if (tag == "smart_barrel") {
            e.mesh = m_smart_barrel_; e.material = mat_smart_barrel_;
            e.local_center = {0.0f, 0.48f, 0.0f}; e.half_extents = {0.32f, 0.48f, 0.32f};
        } else if (tag == "smart_door") {
            e.mesh = m_smart_door_; e.material = mat_smart_door_;
            e.local_center = {0.56f, 1.125f, 0.0f}; e.half_extents = {0.56f, 1.125f, 0.06f};
        } else if (tag == "smart_cover") {
            e.mesh = m_smart_cover_; e.material = mat_smart_cover_;
            e.local_center = {0.0f, 0.54f, 0.0f}; e.half_extents = {1.10f, 0.54f, 0.29f};
        } else if (tag == "smart_turret") {
            e.mesh = m_smart_turret_; e.material = mat_smart_turret_;
            e.local_center = {0.0f, 0.39f, 0.0f}; e.half_extents = {0.24f, 0.39f, 0.34f};
        } else if (tag == "smart_keypad") {
            e.mesh = m_smart_keypad_; e.material = mat_smart_keypad_;
            e.local_center = {0.0f, 0.70f, 0.0f}; e.half_extents = {0.16f, 0.70f, 0.08f};
        } else if (tag == "smart_trigger") {
            e.mesh = m_smart_trigger_; e.material = mat_smart_trigger_;
            e.local_center = {0.0f, 0.275f, 0.0f}; e.half_extents = {0.275f, 0.275f, 0.275f};
        } else if (tag == "smart_guard") {
            e.mesh = m_smart_guard_; e.material = mat_smart_guard_;
            e.local_center = {0.0f, 0.88f, 0.0f}; e.half_extents = {0.34f, 0.88f, 0.34f};
        } else if (tag == "smart_medkit") {
            e.mesh = m_smart_medkit_; e.material = mat_smart_medkit_;
            e.local_center = {0.0f, 0.33f, 0.0f}; e.half_extents = {0.23f, 0.11f, 0.17f};
        } else if (tag == "smart_elevator") {
            e.mesh = m_smart_elevator_; e.material = mat_smart_elevator_;
            e.local_center = {0.0f, 0.09f, 0.0f}; e.half_extents = {1.30f, 0.09f, 1.30f};
        } else if (tag == "wall_blk") {
            e.mesh = m_wall_blk_; e.material = mats_.stone_wall;
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {0.9f, 0.6f, 0.325f};
        } else if (tag == "pillar") {
            e.mesh = m_pillar_; e.material = mats_.stone_wall;
            e.local_center = {0.0f, 1.1f, 0.0f}; e.half_extents = {0.24f, 1.1f, 0.24f};
        } else if (tag == "boulder") {
            e.mesh = m_boulder_; e.material = mats_.stone_wall;
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {0.65f, 0.45f, 0.55f};
        } else if (tag == "slab") {
            e.mesh = m_slab_; e.material = mats_.stone_wall;
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {1.1f, 0.125f, 1.1f};
        } else if (tag == "moss") {
            e.mesh = m_moss_; e.material = mats_.forest_floor;
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {0.85f, 0.35f, 0.75f};
        } else if (tag == "plaster") {
            e.mesh = m_plaster_; e.material = mats_.stone_wall;
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {1.2f, 1.3f, 1.2f};
        } else if (tag == "plane") {
            e.mesh = m_plane_; e.material = limestone_paver_mat_.id ? limestone_paver_mat_ : mats_.dirt_road;
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {8.0f, 0.04f, 8.0f};
        } else if (tag == "sphere") {
            e.mesh = m_test_sphere_; e.material = mat_steel_ball_;
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {0.45f, 0.45f, 0.45f};
        } else if (tag == "light" || e.kind == EntityKind::PointLight) {
            e.mesh = m_light_; e.material = {};
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {0.22f, 0.22f, 0.22f};
        } else if (tag == "cine_cam" || e.kind == EntityKind::CineCamera) {
            e.mesh = m_cine_cam_; e.material = {};
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {0.32f, 0.22f, 0.42f};
        } else if (tag == "player_pawn" || e.kind == EntityKind::PlayerPawn) {
            e.mesh = m_player_pawn_; e.material = {};
            e.local_center = {0.0f, 0.9f, 0.0f}; e.half_extents = {0.38f, 0.9f, 0.38f};
        } else {
            e.mesh = m_crate_; e.material = mat_wood_crate_.id ? mat_wood_crate_ : mats_.wood_props;
            e.local_center = {0.0f, 0.0f, 0.0f}; e.half_extents = {0.425f, 0.425f, 0.425f};
        }
    }

    void configure_smart_actor_preset(CraftEntity& e, SmartActorRole role, renderer::WorldRenderer& world) {
        ensure_smart_actor_assets(world);
        e.smart->enabled = true;
        e.smart->role = role;
        e.smart->destroyed = false;
        e.smart->is_open = false;
        e.smart->state_t = 0.0f;
        e.smart->alert_active = false;
        e.smart->rest_captured = false;
        switch (role) {
            case SmartActorRole::ExplosiveBarrel:
                assign_mesh_from_tag(e, "smart_barrel", world);
                e.has_collider = true;
                e.phys.body_type = physics::BodyType::Dynamic;
                e.phys.shape = physics::ShapeType::Capsule;
                e.phys.material = physics::PhysicsMaterialPreset::Steel;
                e.phys.mass = 34.0f;
                e.smart->max_health = 45.0f;
                e.smart->health = 45.0f;
                e.smart->destructible = true;
                e.smart->explosive = true;
                e.smart->blast_radius = 8.5f;
                e.smart->blast_tnt_kg = 5.5f;
                e.smart->interactable = false;
                e.smart->ai_cover_slot = false;
                e.smart->vaultable = false;
                break;
            case SmartActorRole::InteractiveDoor:
                assign_mesh_from_tag(e, "smart_door", world);
                e.has_collider = true;
                e.phys.body_type = physics::BodyType::Kinematic;
                e.phys.shape = physics::ShapeType::Box;
                e.smart->max_health = 250.0f;
                e.smart->health = 250.0f;
                e.smart->destructible = false;
                e.smart->explosive = false;
                e.smart->interactable = true;
                e.smart->interact_prompt = "Open Door";
                e.smart->trigger_radius = 2.8f;
                e.smart->auto_trigger = false;
                e.smart->locked_actor = false;
                e.smart->door_sliding = false;
                e.smart->open_amount = 95.0f;
                e.smart->open_speed = 3.6f;
                e.smart->ai_cover_slot = false;
                e.smart->vaultable = false;
                break;
            case SmartActorRole::TacticalCover:
                assign_mesh_from_tag(e, "smart_cover", world);
                e.has_collider = true;
                e.phys.body_type = physics::BodyType::Static;
                e.phys.shape = physics::ShapeType::Box;
                e.phys.material = physics::PhysicsMaterialPreset::Concrete;
                e.smart->max_health = 180.0f;
                e.smart->health = 180.0f;
                e.smart->destructible = true;
                e.smart->explosive = false;
                e.smart->interactable = false;
                e.smart->ai_cover_slot = true;
                e.smart->vaultable = true;
                break;
            case SmartActorRole::SecurityTurret:
                assign_mesh_from_tag(e, "smart_turret", world);
                e.has_collider = true;
                e.phys.body_type = physics::BodyType::Kinematic;
                e.phys.shape = physics::ShapeType::Box;
                e.smart->max_health = 75.0f;
                e.smart->health = 75.0f;
                e.smart->destructible = true;
                e.smart->explosive = true;
                e.smart->blast_radius = 5.0f;
                e.smart->blast_tnt_kg = 2.4f;
                e.smart->interactable = true;
                e.smart->interact_prompt = "Hack Turret";
                e.smart->trigger_radius = 2.5f;
                e.smart->scan_arc_deg = 60.0f;
                e.smart->scan_range = 15.0f;
                e.smart->scan_speed = 1.15f;
                e.smart->link_action = SmartLinkAction::AlertAI;
                break;
            case SmartActorRole::KeypadSwitch:
                assign_mesh_from_tag(e, "smart_keypad", world);
                e.has_collider = true;
                e.phys.body_type = physics::BodyType::Static;
                e.smart->destructible = false;
                e.smart->explosive = false;
                e.smart->interactable = true;
                e.smart->interact_prompt = "Activate Keypad";
                e.smart->trigger_radius = 2.4f;
                e.smart->link_action = SmartLinkAction::UnlockAndOpen;
                break;
            case SmartActorRole::TriggerZone:
                assign_mesh_from_tag(e, "smart_trigger", world);
                e.has_collider = false;
                e.casts_shadow = false;
                e.smart->destructible = false;
                e.smart->interactable = false;
                e.smart->auto_trigger = true;
                e.smart->trigger_radius = 3.2f;
                e.smart->trigger_one_shot = true;
                e.smart->link_action = SmartLinkAction::Toggle;
                break;
            case SmartActorRole::EnemyGuard:
                assign_mesh_from_tag(e, "smart_guard", world);
                e.has_collider = false;
                e.casts_shadow = false;
                e.smart->destructible = false;
                e.smart->interactable = false;
                break;
            case SmartActorRole::MedkitPickup:
                assign_mesh_from_tag(e, "smart_medkit", world);
                e.has_collider = false;
                e.smart->destructible = false;
                e.smart->interactable = false;
                e.smart->trigger_radius = 1.45f;
                e.smart->max_health = 40.0f; // Heal amount (+40 HP)
                e.smart->health = 40.0f;
                break;
            case SmartActorRole::ElevatorPlatform:
                assign_mesh_from_tag(e, "smart_elevator", world);
                e.has_collider = true;
                e.phys.body_type = physics::BodyType::Kinematic;
                e.smart->destructible = false;
                e.smart->interactable = true;
                e.smart->interact_prompt = "Ride Elevator";
                e.smart->trigger_radius = 2.0f;
                e.smart->auto_trigger = false;
                e.smart->open_amount = 4.2f; // vertical travel height (m)
                e.smart->open_speed = 1.6f;
                break;
            default:
                e.smart->max_health = 100.0f;
                e.smart->health = 100.0f;
                break;
        }
    }

    [[nodiscard]] std::string sanitize_prefab_stem(std::string_view raw) const {
        std::string out;
        out.reserve(raw.size());
        for (char c : raw) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-') {
                out.push_back(c);
            } else if (c == ' ') {
                out.push_back('_');
            }
        }
        if (out.empty()) out = "SmartActor";
        return out;
    }

    // Serialize a list of entities (relative to root index 0) into a .nova.prefab.json file
    bool write_smart_actor_prefab_file(const std::filesystem::path& abs_path,
                                       const std::vector<const CraftEntity*>& parts,
                                       const std::string& actor_name) const {
        if (parts.empty()) return false;
        std::error_code ec;
        std::filesystem::create_directories(abs_path.parent_path(), ec);
        std::ostringstream f; // buffered, then written atomically so a failed save never truncates the prefab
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
        const CraftEntity& root = *parts[0];
        const Vec3 base_pos = root.position;
        f << "{\n"
          << "  \"format\": \"NOVA_SMART_ACTOR\",\n"
          << "  \"version\": 1,\n"
          << std::format("  \"name\": \"{}\",\n", esc(actor_name))
          << std::format("  \"role\": {},\n", static_cast<int>(root.smart->role))
          << "  \"parts\": [\n";
        for (usize i = 0; i < parts.size(); ++i) {
            const CraftEntity& e = *parts[i];
            const Vec3 rel_p = e.position - base_pos;
            const std::string mtag = infer_mesh_tag(e);
            f << std::format(
                "    {{\"name\":\"{}\",\"kind\":{},\"mesh_tag\":\"{}\",\"source\":\"{}\",\"mat_asset\":\"{}\","
                "\"pos\":[{:.4f},{:.4f},{:.4f}],\"rot\":[{:.2f},{:.2f},{:.2f}],\"scale\":[{:.4f},{:.4f},{:.4f}],"
                "\"lc\":[{:.4f},{:.4f},{:.4f}],\"he\":[{:.4f},{:.4f},{:.4f}],"
                "\"collider\":{},\"body\":{},\"shape\":{},\"pmat\":{},\"mass\":{:.2f},"
                "\"light_type\":{},\"light_color\":[{:.3f},{:.3f},{:.3f}],\"light_intensity\":{:.3f},\"light_range\":{:.3f},"
                "\"script\":\"{}\",\"script_on\":{},\"script_ed\":{},"
                "\"smart_on\":{},\"role\":{},\"max_hp\":{:.2f},\"destr\":{},\"expl\":{},\"blast_r\":{:.2f},\"blast_tnt\":{:.2f},"
                "\"inter\":{},\"prompt\":\"{}\",\"trig_r\":{:.2f},\"auto_trig\":{},\"locked_a\":{},\"slide\":{},\"open_amt\":{:.2f},\"open_spd\":{:.2f},"
                "\"cover\":{},\"vault\":{},\"scan_arc\":{:.2f},\"scan_rng\":{:.2f},\"scan_spd\":{:.2f},\"lact\":{},\"once\":{},\"pawn\":\"{}\",\"aib\":\"{}\"}}{}\n",
                esc(e.name), static_cast<int>(e.kind), esc(mtag),
                esc(project_source_reference(e.source_path)), esc(e.material_path),
                rel_p.x, rel_p.y, rel_p.z,
                e.rotation_deg.x, e.rotation_deg.y, e.rotation_deg.z,
                e.scale.x, e.scale.y, e.scale.z,
                e.local_center.x, e.local_center.y, e.local_center.z,
                e.half_extents.x, e.half_extents.y, e.half_extents.z,
                e.has_collider ? "true" : "false", static_cast<int>(e.phys.body_type),
                static_cast<int>(e.phys.shape), static_cast<int>(e.phys.material), e.phys.mass,
                static_cast<int>(e.light->type), e.light->color.x, e.light->color.y, e.light->color.z,
                e.light->intensity, e.light->range,
                esc(e.script_path), e.script_enabled ? "true" : "false", e.script_run_in_editor ? "true" : "false",
                e.smart->enabled ? "true" : "false", static_cast<int>(e.smart->role),
                e.smart->max_health, e.smart->destructible ? "true" : "false", e.smart->explosive ? "true" : "false",
                e.smart->blast_radius, e.smart->blast_tnt_kg,
                e.smart->interactable ? "true" : "false", esc(e.smart->interact_prompt),
                e.smart->trigger_radius, e.smart->auto_trigger ? "true" : "false",
                e.smart->locked_actor ? "true" : "false", e.smart->door_sliding ? "true" : "false",
                e.smart->open_amount, e.smart->open_speed,
                e.smart->ai_cover_slot ? "true" : "false", e.smart->vaultable ? "true" : "false",
                e.smart->scan_arc_deg, e.smart->scan_range, e.smart->scan_speed,
                static_cast<int>(e.smart->link_action), e.smart->trigger_one_shot ? "true" : "false",
                esc(e.smart->ai_pawn_asset), esc(nova::gameplay::actor::ai_brain_to_text(e.smart->ai_brain)),
                (i + 1u < parts.size()) ? "," : "");
        }
        f << "  ]\n}\n";
        return core::write_file_atomic(abs_path, f.str()).has_value();
    }

    // Seed the 4 AAA Starter Smart Actors into Assets/Prefabs/ (idempotent — never overwrites user edits!)
    void ensure_starter_smart_actors_on_disk(renderer::WorldRenderer& world, bool force_write = false) {
        if (smart_starters_seeded_ && !force_write) return;
        const std::filesystem::path root = asset_vfs_.root();
        if (root.empty()) return;
        smart_starters_seeded_ = true;
        ensure_smart_actor_assets(world);
        const std::filesystem::path pdir = root / "Prefabs";
        std::error_code ec;
        std::filesystem::create_directories(pdir, ec);

        auto write_starter = [&](const char* fname, const char* actor_name, SmartActorRole role,
                                 bool add_accent_light, const Vec3& l_off, const Vec3& l_col, f32 l_int, f32 l_rng) {
            const std::filesystem::path fp = pdir / fname;
            if (!force_write && std::filesystem::exists(fp, ec)) return;
            CraftEntity base{};
            base.name = actor_name;
            base.kind = EntityKind::Mesh;
            configure_smart_actor_preset(base, role, world);
            base.smart->prefab_path = std::string("Prefabs/") + fname;
            CraftEntity light{};
            std::vector<const CraftEntity*> parts{&base};
            if (add_accent_light) {
                light.name = std::string(actor_name) + "_BeaconLight";
                light.kind = EntityKind::PointLight;
                light.mesh = m_light_;
                light.position = l_off;
                light.light->type = renderer::LightType::Point;
                light.light->color = l_col;
                light.light->intensity = l_int;
                light.light->range = l_rng;
                light.light->radius = 0.08f;
                light.has_collider = false;
                light.casts_shadow = false;
                light.smart->enabled = true;
                light.smart->role = role;
                light.smart->mesh_tag = "light";
                parts.push_back(&light);
            }
            (void)write_smart_actor_prefab_file(fp, parts, actor_name);
        };

        write_starter("Explosive_Barrel.nova.prefab.json", "Explosive_Barrel", SmartActorRole::ExplosiveBarrel,
                      false, {}, {}, 0.0f, 0.0f);
        write_starter("Interactive_Door.nova.prefab.json", "Interactive_Door", SmartActorRole::InteractiveDoor,
                      false, {}, {}, 0.0f, 0.0f);
        write_starter("Tactical_Cover_Barrier.nova.prefab.json", "Tactical_Cover_Barrier", SmartActorRole::TacticalCover,
                      false, {}, {}, 0.0f, 0.0f);
        write_starter("Security_Turret.nova.prefab.json", "Security_Turret", SmartActorRole::SecurityTurret,
                      true, {0.0f, 0.58f, -0.34f}, {1.0f, 0.16f, 0.12f}, 9.0f, 6.5f);
        write_starter("Keypad_Switch.nova.prefab.json", "Keypad_Switch", SmartActorRole::KeypadSwitch,
                      true, {0.0f, 1.18f, -0.14f}, {0.16f, 0.88f, 1.0f}, 4.5f, 3.2f);
        write_starter("Trigger_Zone.nova.prefab.json", "Trigger_Zone", SmartActorRole::TriggerZone,
                      false, {}, {}, 0.0f, 0.0f);
        write_starter("Enemy_Guard.nova.prefab.json", "Enemy_Guard", SmartActorRole::EnemyGuard,
                      false, {}, {}, 0.0f, 0.0f);
        write_starter("Medkit_Pickup.nova.prefab.json", "Medkit_Pickup", SmartActorRole::MedkitPickup,
                      true, {0.0f, 0.55f, 0.0f}, {0.16f, 0.96f, 0.56f}, 4.5f, 3.0f);
        write_starter("Elevator_Platform.nova.prefab.json", "Elevator_Platform", SmartActorRole::ElevatorPlatform,
                      false, {}, {}, 0.0f, 0.0f);
        asset_vfs_.request_rescan();
    }

    // Save selected entity (or full multi-part group / multi-selection) as a reusable .nova.prefab.json Smart Actor!
    bool save_selected_as_smart_actor(renderer::WorldRenderer& world, const std::string& custom_name = {}) {
        if (!actor_asset_writes_allowed("saving a Smart Actor")) return false;
        if (selected < 0 || selected >= static_cast<int>(entities.size())) {
            toast("Select an object first to save as Smart Actor");
            return false;
        }
        const auto& primary = entities[static_cast<usize>(selected)];
        if (primary.is_static_village) {
            toast("Cannot save static village base layer as Smart Actor");
            return false;
        }
        std::vector<int> indices;
        std::unordered_set<int> seen;
        auto collect = [&](int idx) {
            if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
            const auto& e = entities[static_cast<usize>(idx)];
            if (e.is_static_village) return;
            if (e.group_id != 0u) {
                for (usize i = 0; i < entities.size(); ++i) {
                    if (entities[i].group_id == e.group_id && seen.insert(static_cast<int>(i)).second) {
                        indices.push_back(static_cast<int>(i));
                    }
                }
            } else if (seen.insert(idx).second) {
                indices.push_back(idx);
            }
        };
        collect(selected);
        if (multi_selected_.size() > 1u && multi_selected_.contains(selected)) {
            std::vector<int> ms(multi_selected_.begin(), multi_selected_.end());
            std::sort(ms.begin(), ms.end());
            for (int idx : ms) collect(idx);
        }
        if (indices.empty()) return false;

        const std::string stem = sanitize_prefab_stem(custom_name.empty() ? primary.name : custom_name);
        const std::string rel = "Prefabs/" + stem + ".nova.prefab.json";
        const std::filesystem::path abs = asset_vfs_.root() / std::filesystem::path(rel);

        // Saving over an existing prefab: its other instances keep their overrides and follow the new version.
        capture_prefab_overrides(rel);
        // Enable Smart Actor metadata on root before saving
        for (int idx : indices) {
            auto& e = entities[static_cast<usize>(idx)];
            e.smart->enabled = true;
            if (e.smart->role == SmartActorRole::None) e.smart->role = SmartActorRole::CustomPrefab;
            e.smart->prefab_path = rel;
            e.smart->override_mask = 0u;
            e.smart->overrides_known = true;
            if (e.smart->prefab_instance_id == 0u) e.smart->prefab_instance_id = next_prefab_instance_id_++;
        }
        std::vector<const CraftEntity*> ptrs;
        ptrs.reserve(indices.size());
        for (int idx : indices) ptrs.push_back(&entities[static_cast<usize>(idx)]);

        if (!write_smart_actor_prefab_file(abs, ptrs, stem)) {
            toast("Failed to write Smart Actor: " + rel);
            return false;
        }
        (void)propagate_prefab_to_instances(rel);
        asset_vfs_.request_rescan();
        (void)world;
        toast("Saved Smart Actor -> " + rel + " (Drag & Drop from Prefabs/)");
        return true;
    }

    // Spawn a Smart Actor from either half of a legacy pair: geometry from `X.nova.prefab.json`, then the
    // Actor Studio sidecar `X.nova.actor.json` (if any) is applied so new instances match the edited asset.
    int spawn_smart_actor_from_file(const std::filesystem::path& abs_path, const Vec3& drop_pos,
                                    f32 yaw_deg, renderer::WorldRenderer& world) {
        std::error_code ec;
        const auto legacy = legacy_prefab_for(abs_path);
        const bool has_legacy = std::filesystem::exists(legacy, ec);
        const int idx = spawn_smart_actor_from_legacy_file(has_legacy ? legacy : abs_path, drop_pos, yaw_deg, world);
        if (idx < 0 || !has_legacy) return idx;
        const auto sidecar = actor_sidecar_for(legacy);
        gameplay::actor::ActorAsset sidecar_asset{};
        if (sidecar != legacy && std::filesystem::exists(sidecar, ec) &&
            gameplay::actor::load_actor_file(sidecar, sidecar_asset)) {
            (void)sync_actor_asset_to_scene(sidecar_asset, {}, idx, /*keep_instance_overrides=*/false);
        }
        return idx;
    }

    // Spawn a .nova.prefab.json Smart Actor at drop_pos with yaw_deg rotation!
    int spawn_smart_actor_from_legacy_file(const std::filesystem::path& abs_path, const Vec3& drop_pos,
                                           f32 yaw_deg, renderer::WorldRenderer& world) {
        std::ifstream f(abs_path, std::ios::binary);
        if (!f) {
            toast("Smart Actor file not found: " + abs_path.filename().string());
            return -1;
        }
        ensure_smart_actor_assets(world);

        auto find_str = [](const std::string& s, const char* key, std::string& out) -> bool {
            const std::string pat = std::string("\"") + key + "\":\"";
            const usize p = s.find(pat);
            if (p == std::string::npos) return false;
            usize i = p + pat.size();
            std::string v;
            while (i < s.size() && s[i] != '"') {
                if (s[i] == '\\' && i + 1 < s.size()) ++i;
                v.push_back(s[i++]);
            }
            out = std::move(v);
            return true;
        };
        auto find_f32 = [](const std::string& s, const char* key, f32& out) -> bool {
            const std::string pat = std::string("\"") + key + "\":";
            const usize p = s.find(pat);
            if (p == std::string::npos) return false;
            try { out = std::stof(s.substr(p + pat.size())); return true; } catch (...) { return false; }
        };
        auto find_int = [](const std::string& s, const char* key, int& out) -> bool {
            const std::string pat = std::string("\"") + key + "\":";
            const usize p = s.find(pat);
            if (p == std::string::npos) return false;
            try { out = std::stoi(s.substr(p + pat.size())); return true; } catch (...) { return false; }
        };
        auto find_bool = [](const std::string& s, const char* key, bool& out) -> bool {
            const std::string pat = std::string("\"") + key + "\":";
            const usize p = s.find(pat);
            if (p == std::string::npos) return false;
            const std::string sub = s.substr(p + pat.size(), 6);
            if (sub.rfind("true", 0) == 0) { out = true; return true; }
            if (sub.rfind("false", 0) == 0) { out = false; return true; }
            return false;
        };
        auto find_vec3 = [](const std::string& s, const char* key, Vec3& out) -> bool {
            const std::string pat = std::string("\"") + key + "\":[";
            const usize p = s.find(pat);
            if (p == std::string::npos) return false;
            const usize e = s.find(']', p + pat.size());
            if (e == std::string::npos) return false;
            std::string body = s.substr(p + pat.size(), e - (p + pat.size()));
            f32 vals[3]{out.x, out.y, out.z};
            usize cur = 0;
            for (int k = 0; k < 3; ++k) {
                const usize cm = body.find(',', cur);
                try { vals[k] = std::stof(body.substr(cur, cm == std::string::npos ? std::string::npos : cm - cur)); }
                catch (...) { return false; }
                if (cm == std::string::npos) break;
                cur = cm + 1;
            }
            out = {vals[0], vals[1], vals[2]};
            return true;
        };

        std::vector<std::string> part_lines;
        std::string line;
        std::string actor_title = abs_path.stem().string();
        std::string builtin_spawner;
        while (std::getline(f, line)) {
            if (line.find("\"builtin_spawner\"") != std::string::npos) {
                (void)find_str(line, "builtin_spawner", builtin_spawner);
            }
            if (line.find("\"mesh_tag\"") != std::string::npos && line.find("\"pos\":[") != std::string::npos) {
                part_lines.push_back(line);
            } else if (line.find("\"name\":") != std::string::npos && part_lines.empty()) {
                (void)find_str(line, "name", actor_title);
            }
        }
        if (builtin_spawner == "rose_de_mai_bottle") {
            return spawn_rose_de_mai_bottle(world, drop_pos, yaw_deg);
        }
        if (part_lines.empty()) {
            toast("Invalid Smart Actor file: " + abs_path.filename().string());
            return -1;
        }

        // Compute relative prefab_path inside Assets root when possible
        std::string rel_prefab = abs_path.filename().string();
        {
            std::error_code ec;
            const auto rel = std::filesystem::relative(abs_path, asset_vfs_.root(), ec);
            if (!ec && !rel.empty() && rel.string().rfind("..", 0) != 0) {
                rel_prefab = rel.generic_string();
            }
        }

        push_undo("Spawn Smart Actor " + actor_title);
        const u32 inst_id = next_prefab_instance_id_++;
        const u32 gid = (part_lines.size() > 1u) ? next_group_id_++ : 0u;
        const f32 yr = math::radians(yaw_deg);
        const f32 cy = std::cos(yr);
        const f32 sy = std::sin(yr);

        int first_idx = -1;
        for (const std::string& pl : part_lines) {
            CraftEntity e{};
            e.name = actor_title;
            (void)find_str(pl, "name", e.name);
            int kind_i = 0;
            if (find_int(pl, "kind", kind_i)) e.kind = static_cast<EntityKind>(kind_i);
            std::string mtag = "crate";
            (void)find_str(pl, "mesh_tag", mtag);
            assign_mesh_from_tag(e, mtag, world);

            Vec3 rel_p{0.0f, 0.0f, 0.0f}, rot{0.0f, 0.0f, 0.0f}, scl{1.0f, 1.0f, 1.0f};
            (void)find_vec3(pl, "pos", rel_p);
            (void)find_vec3(pl, "rot", rot);
            (void)find_vec3(pl, "scale", scl);
            (void)find_vec3(pl, "lc", e.local_center);
            (void)find_vec3(pl, "he", e.half_extents);

            // Rotate part offset around root Y axis
            const Vec3 rot_off{rel_p.x * cy + rel_p.z * sy, rel_p.y, -rel_p.x * sy + rel_p.z * cy};
            e.position = drop_pos + rot_off;
            e.rotation_deg = {rot.x, rot.y + yaw_deg, rot.z};
            e.scale = scl;
            e.group_id = gid;

            int bi = 0, shi = 0, pmi = 0, lti = 0, role_i = 0;
            (void)find_bool(pl, "collider", e.has_collider);
            if (find_int(pl, "body", bi)) e.phys.body_type = static_cast<physics::BodyType>(bi);
            if (find_int(pl, "shape", shi)) e.phys.shape = static_cast<physics::ShapeType>(shi);
            if (find_int(pl, "pmat", pmi)) e.phys.material = static_cast<physics::PhysicsMaterialPreset>(pmi);
            (void)find_f32(pl, "mass", e.phys.mass);
            if (find_int(pl, "light_type", lti)) e.light->type = static_cast<renderer::LightType>(lti);
            (void)find_vec3(pl, "light_color", e.light->color);
            (void)find_f32(pl, "light_intensity", e.light->intensity);
            (void)find_f32(pl, "light_range", e.light->range);
            (void)find_str(pl, "script", e.script_path);
            (void)find_bool(pl, "script_on", e.script_enabled);
            (void)find_bool(pl, "script_ed", e.script_run_in_editor);
            (void)find_str(pl, "source", e.source_path);
            (void)find_str(pl, "mat_asset", e.material_path);

            // Smart Actor metadata
            e.smart->enabled = true;
            (void)find_bool(pl, "smart_on", e.smart->enabled);
            if (find_int(pl, "role", role_i)) e.smart->role = static_cast<SmartActorRole>(role_i);
            e.smart->prefab_path = rel_prefab;
            e.smart->prefab_instance_id = inst_id;
            (void)find_f32(pl, "max_hp", e.smart->max_health);
            e.smart->health = e.smart->max_health;
            (void)find_bool(pl, "destr", e.smart->destructible);
            (void)find_bool(pl, "expl", e.smart->explosive);
            (void)find_f32(pl, "blast_r", e.smart->blast_radius);
            (void)find_f32(pl, "blast_tnt", e.smart->blast_tnt_kg);
            (void)find_bool(pl, "inter", e.smart->interactable);
            (void)find_str(pl, "prompt", e.smart->interact_prompt);
            (void)find_f32(pl, "trig_r", e.smart->trigger_radius);
            (void)find_bool(pl, "auto_trig", e.smart->auto_trigger);
            (void)find_bool(pl, "locked_a", e.smart->locked_actor);
            (void)find_bool(pl, "slide", e.smart->door_sliding);
            (void)find_f32(pl, "open_amt", e.smart->open_amount);
            (void)find_f32(pl, "open_spd", e.smart->open_speed);
            (void)find_bool(pl, "cover", e.smart->ai_cover_slot);
            (void)find_bool(pl, "vault", e.smart->vaultable);
            (void)find_f32(pl, "scan_arc", e.smart->scan_arc_deg);
            (void)find_f32(pl, "scan_rng", e.smart->scan_range);
            (void)find_f32(pl, "scan_spd", e.smart->scan_speed);
            int lact_i = 0;
            if (find_int(pl, "lact", lact_i)) e.smart->link_action = static_cast<SmartLinkAction>(lact_i);
            (void)find_bool(pl, "once", e.smart->trigger_one_shot);
            (void)find_str(pl, "pawn", e.smart->ai_pawn_asset);
            if (std::string aib; find_str(pl, "aib", aib)) nova::gameplay::actor::ai_brain_from_text(aib, e.smart->ai_brain);
            e.smart->destroyed = false;
            e.smart->is_open = false;
            e.smart->state_t = 0.0f;
            e.smart->rest_captured = false;

            // If this prefab part wraps a real external .glb/.gltf model, stream the authentic 3D model
            // directly with the SmartActorData attached (no duplicate placeholder mesh!).
            if (mtag == "source" && !e.source_path.empty()) {
                const auto sp = resolve_script_path(e.source_path);
                if (std::filesystem::exists(sp)) {
                    QueuedImport qi{};
                    qi.path = sp;
                    qi.spawn_pos = e.position;
                    qi.scale_mode = import_scale_mode;
                    qi.has_saved_state = true;
                    qi.saved_rot = e.rotation_deg;
                    qi.saved_scale = e.scale;
                    qi.saved_visible = true;
                    qi.saved_collider = e.has_collider;
                    qi.saved_script_path = e.script_path;
                    qi.saved_script_enabled = e.script_enabled;
                    qi.saved_script_run_in_editor = e.script_run_in_editor;
                    qi.saved_name = e.name;
                    qi.saved_smart = e.smart.get();
                    import_queue_.push_back(std::move(qi));
                    if (!import_job_) start_next_async_import();
                    continue;
                }
            }

            // Optional .nova.mat.json material asset restore
            entities.push_back(std::move(e));
            const int idx = static_cast<int>(entities.size()) - 1;
            if (first_idx < 0) first_idx = idx;
            auto& pushed = entities[static_cast<usize>(idx)];
            if (!pushed.material_path.empty()) {
                const auto mp = asset_vfs_.root() / std::filesystem::path(pushed.material_path);
                if (std::filesystem::exists(mp)) (void)apply_material_asset_to_entity(mp, idx, world);
            }
        }

        if (first_idx >= 0) {
            select_single(first_idx);
            inspector_tab = InspectorTab::Object;
            right_panel_open = true;
            inspect_sky = false;
            inspect_camera = false;
            physics_world_dirty_ = true;
            world.invalidate_contact_ao();
            world.invalidate_shadows();
            toast("Spawned Smart Actor: " + actor_title);
        }
        return first_idx;
    }

    // What a fresh spawn of the prefab at `abs` looks like right now (part values, then the Actor Studio sidecar on
    // top, exactly as spawn_smart_actor_from_file does). Uses the part whose mesh tag matches, else the first part.
    [[nodiscard]] bool read_prefab_reference(const std::filesystem::path& abs, CraftEntity& ref,
                                             std::string_view prefer_mesh_tag = {}) const {
        std::ifstream f(abs, std::ios::binary);
        if (!f) return false;
        std::string line;
        std::string first;
        bool found = false;
        const std::string want = "\"mesh_tag\":\"" + std::string(prefer_mesh_tag) + "\"";
        std::string cur;
        while (std::getline(f, cur)) {
            if (cur.find("\"mesh_tag\"") == std::string::npos || cur.find("\"pos\":[") == std::string::npos) continue;
            if (first.empty()) first = cur;
            if (!prefer_mesh_tag.empty() && cur.find(want) != std::string::npos) {
                line = std::move(cur);
                found = true;
                break;
            }
        }
        if (!found) {
            if (first.empty()) return false;
            line = std::move(first);
        }
        auto token = [&line](std::string_view key) -> std::optional<std::string> {
            const std::string pat = "\"" + std::string(key) + "\":";
            usize p = line.find(pat);
            if (p == std::string::npos) return std::nullopt;
            p += pat.size();
            std::string v;
            if (p < line.size() && line[p] == '"') {
                for (++p; p < line.size() && line[p] != '"'; ++p) {
                    if (line[p] == '\\' && p + 1 < line.size()) ++p;
                    v.push_back(line[p]);
                }
                return v;
            }
            while (p < line.size() && line[p] != ',' && line[p] != '}') v.push_back(line[p++]);
            return v;
        };
        auto rf = [&](std::string_view k, f32& dst) { if (auto t = token(k)) dst = std::strtof(t->c_str(), nullptr); };
        auto rb = [&](std::string_view k, bool& dst) { if (auto t = token(k)) dst = (*t == "true"); };
        auto rs = [&](std::string_view k, std::string& dst) { if (auto t = token(k)) dst = *t; };
        if (auto t = token("role")) ref.smart->role = static_cast<SmartActorRole>(std::atoi(t->c_str()));
        if (auto t = token("body")) ref.phys.body_type = static_cast<physics::BodyType>(std::atoi(t->c_str()));
        rf("max_hp", ref.smart->max_health);
        rb("destr", ref.smart->destructible);
        rb("expl", ref.smart->explosive);
        rf("blast_r", ref.smart->blast_radius);
        rf("blast_tnt", ref.smart->blast_tnt_kg);
        rb("inter", ref.smart->interactable);
        rs("prompt", ref.smart->interact_prompt);
        rf("trig_r", ref.smart->trigger_radius);
        rb("auto_trig", ref.smart->auto_trigger);
        rb("locked_a", ref.smart->locked_actor);
        rb("slide", ref.smart->door_sliding);
        rf("open_amt", ref.smart->open_amount);
        rf("open_spd", ref.smart->open_speed);
        rb("cover", ref.smart->ai_cover_slot);
        rb("vault", ref.smart->vaultable);
        rf("scan_arc", ref.smart->scan_arc_deg);
        rf("scan_rng", ref.smart->scan_range);
        rf("scan_spd", ref.smart->scan_speed);
        rs("script", ref.script_path);
        rb("script_on", ref.script_enabled);
        rs("pawn", ref.smart->ai_pawn_asset);

        const auto sidecar = actor_sidecar_for(abs);
        std::error_code ec;
        gameplay::actor::ActorAsset side{};
        if (sidecar != abs && std::filesystem::exists(sidecar, ec) && gameplay::actor::load_actor_file(sidecar, side)) {
            write_actor_params_to_entity(side, ref);
        }
        return true;
    }

    // ---- Prefab instance overrides ---------------------------------------------------------------------------
    // Each linked instance carries a sticky mask of the fields it overrides (saved with the scene). Whenever the
    // prefab is written from Studio, overrides are captured against the old prefab first, then every instance
    // takes the new prefab values in all fields it does not override.
    using SmartOverrideField = nova::editor::OverrideField<CraftEntity>;
    static bool ovr_same_f(f32 a, f32 b) { return std::abs(a - b) <= 0.006f; } // prefab files store 2 decimals
    template <class V> static bool ovr_same(const V& a, const V& b) { return a == b; }

    [[nodiscard]] static std::span<const SmartOverrideField> smart_override_fields() {
        // Keys are the prefab-file keys and are persisted in scenes: never rename one.
#define NOVA_OVF(KEY, LABEL, EQ, M)                                                                          \
    SmartOverrideField{KEY, LABEL, [](const CraftEntity& a, const CraftEntity& b) { return EQ(a.M, b.M); }, \
                       [](CraftEntity& d, const CraftEntity& s) { d.M = s.M; }}
        static const SmartOverrideField k[] = {
            NOVA_OVF("role", "Role", ovr_same, smart->role),
            NOVA_OVF("max_hp", "Health", ovr_same_f, smart->max_health),
            NOVA_OVF("destr", "Destructible", ovr_same, smart->destructible),
            NOVA_OVF("expl", "Explosive", ovr_same, smart->explosive),
            NOVA_OVF("blast_r", "Blast Radius", ovr_same_f, smart->blast_radius),
            NOVA_OVF("blast_tnt", "Blast TNT", ovr_same_f, smart->blast_tnt_kg),
            NOVA_OVF("inter", "Interactable", ovr_same, smart->interactable),
            NOVA_OVF("prompt", "Prompt", ovr_same, smart->interact_prompt),
            NOVA_OVF("trig_r", "Trigger Radius", ovr_same_f, smart->trigger_radius),
            NOVA_OVF("auto_trig", "Auto Trigger", ovr_same, smart->auto_trigger),
            NOVA_OVF("locked_a", "Locked", ovr_same, smart->locked_actor),
            NOVA_OVF("slide", "Sliding", ovr_same, smart->door_sliding),
            NOVA_OVF("open_amt", "Open Amount", ovr_same_f, smart->open_amount),
            NOVA_OVF("open_spd", "Open Speed", ovr_same_f, smart->open_speed),
            NOVA_OVF("cover", "AI Cover", ovr_same, smart->ai_cover_slot),
            NOVA_OVF("vault", "Vaultable", ovr_same, smart->vaultable),
            NOVA_OVF("scan_arc", "Scan Arc", ovr_same_f, smart->scan_arc_deg),
            NOVA_OVF("scan_rng", "Scan Range", ovr_same_f, smart->scan_range),
            NOVA_OVF("scan_spd", "Scan Speed", ovr_same_f, smart->scan_speed),
            NOVA_OVF("script", "Script", ovr_same, script_path),
            NOVA_OVF("script_on", "Script Enabled", ovr_same, script_enabled),
            NOVA_OVF("body", "Body Type", ovr_same, phys.body_type),
            NOVA_OVF("pawn", "Pawn Asset", ovr_same, smart->ai_pawn_asset),
        };
#undef NOVA_OVF
        return k;
    }

    struct PrefabRefCache {
        std::filesystem::file_time_type prefab_t{};
        std::filesystem::file_time_type sidecar_t{};
        bool tried = false;
        bool ok = false;
        CraftEntity ref{};
    };
    std::unordered_map<std::string, PrefabRefCache> prefab_ref_cache_; // key: prefab rel path | part mesh tag

    // Current prefab values for the part this instance came from; nullptr if not linked or unreadable.
    const CraftEntity* prefab_reference_for(const CraftEntity& e) {
        if (!e.smart->enabled || e.smart->prefab_path.empty()) return nullptr;
        ensure_vfs_initialized();
        const auto abs = asset_vfs_.root() / std::filesystem::path(e.smart->prefab_path);
        std::error_code ec;
        const auto pt = std::filesystem::last_write_time(abs, ec);
        if (ec) return nullptr;
        auto st = std::filesystem::last_write_time(actor_sidecar_for(abs), ec);
        if (ec) st = {};
        const std::string mtag = infer_mesh_tag(e);
        auto& c = prefab_ref_cache_[e.smart->prefab_path + '|' + mtag];
        if (!c.tried || c.prefab_t != pt || c.sidecar_t != st) {
            c.tried = true;
            c.prefab_t = pt;
            c.sidecar_t = st;
            c.ref = CraftEntity{};
            c.ok = read_prefab_reference(abs, c.ref, mtag);
        }
        return c.ok ? &c.ref : nullptr;
    }

    // Records fields where `e` currently differs from its prefab (no-op in Play: runtime state is not authoring).
    void refresh_smart_overrides(CraftEntity& e) {
        if (!editor_mode) return;
        if (const CraftEntity* ref = prefab_reference_for(e)) {
            e.smart->override_mask =
                nova::editor::detect_overrides(smart_override_fields(), e, *ref, e.smart->override_mask);
            e.smart->overrides_known = true;
        }
    }

    // Call BEFORE writing the prefab or its sidecar at `rel`.
    void capture_prefab_overrides(const std::string& rel, int skip_idx = -1) {
        for (usize i = 0; i < entities.size(); ++i) {
            auto& e = entities[i];
            if (static_cast<int>(i) == skip_idx || !e.smart->enabled || e.smart->prefab_path != rel) continue;
            refresh_smart_overrides(e);
        }
    }

    // Call AFTER writing the prefab or its sidecar at `rel`. Returns the number of instances updated.
    int propagate_prefab_to_instances(const std::string& rel, int skip_idx = -1) {
        prefab_ref_cache_.clear();
        int n = 0;
        for (usize i = 0; i < entities.size(); ++i) {
            auto& e = entities[i];
            if (static_cast<int>(i) == skip_idx || !e.smart->enabled || e.smart->prefab_path != rel) continue;
            const CraftEntity* ref = prefab_reference_for(e);
            if (!ref) continue;
            (void)nova::editor::merge_from_prefab(smart_override_fields(), e, *ref, e.smart->override_mask);
            e.smart->health = std::min(e.smart->health, e.smart->max_health);
            e.smart->overrides_known = true;
            ++n;
        }
        return n;
    }

    [[nodiscard]] usize count_instance_overrides(const std::string& rel) const {
        usize n = 0;
        for (const auto& e : entities) {
            if (e.smart->enabled && e.smart->prefab_path == rel) n += nova::editor::override_count(e.smart->override_mask);
        }
        return n;
    }

    // Unity/UE-style Apply Overrides: saves instance changes back to .nova.prefab.json & syncs ALL matching instances in scene!
    void apply_smart_actor_to_prefab(int ent_idx, renderer::WorldRenderer& world) {
        if (ent_idx < 0 || ent_idx >= static_cast<int>(entities.size())) return;
        if (!actor_asset_writes_allowed("applying overrides to a prefab")) return;
        const CraftEntity src = entities[static_cast<usize>(ent_idx)];
        if (src.smart->prefab_path.empty()) {
            (void)save_selected_as_smart_actor(world);
            return;
        }
        const std::filesystem::path abs = asset_vfs_.root() / std::filesystem::path(src.smart->prefab_path);
        std::vector<const CraftEntity*> parts;
        if (src.group_id != 0u) {
            for (const auto& e : entities) {
                if (e.group_id == src.group_id) parts.push_back(&e);
            }
        } else {
            parts.push_back(&entities[static_cast<usize>(ent_idx)]);
        }
        // Other instances keep what they override: capture that against the prefab as they knew it.
        capture_prefab_overrides(src.smart->prefab_path, ent_idx);
        if (!write_smart_actor_prefab_file(abs, parts, src.name)) {
            toast("Failed to apply overrides to " + src.smart->prefab_path);
            return;
        }
        // Keep the Actor Studio sidecar in step, otherwise it would override this Apply on the next spawn.
        {
            const auto sidecar = actor_sidecar_for(abs);
            std::error_code ec;
            gameplay::actor::ActorAsset side{};
            if (sidecar != abs && std::filesystem::exists(sidecar, ec) && gameplay::actor::load_actor_file(sidecar, side)) {
                apply_entity_params_to_asset(src, side);
                if (!gameplay::actor::save_actor_file(sidecar, side)) {
                    toast("Warning: could not update " + sidecar.filename().string());
                }
            }
        }
        push_undo("Apply Smart Actor " + src.name);
        // The applied parts now ARE the prefab; every other instance follows it except where it overrides.
        for (auto& e : entities) {
            if (src.group_id != 0u ? e.group_id == src.group_id : &e == &entities[static_cast<usize>(ent_idx)]) {
                e.smart->override_mask = 0u;
                e.smart->overrides_known = true;
            }
        }
        const int synced = propagate_prefab_to_instances(src.smart->prefab_path, ent_idx) -
                           (src.group_id != 0u ? static_cast<int>(parts.size()) - 1 : 0);
        const usize kept = count_instance_overrides(src.smart->prefab_path);
        toast(std::format("Applied Smart Actor to {} (synced {} instance part{}, {} instance override{} kept)",
                          src.smart->prefab_path, synced, synced == 1 ? "" : "s", kept, kept == 1u ? "" : "s"));
    }

    // Revert an instance's Smart Actor parameters back to its .nova.prefab.json asset
    void revert_smart_actor_from_prefab(int ent_idx, renderer::WorldRenderer& world) {
        if (ent_idx < 0 || ent_idx >= static_cast<int>(entities.size())) return;
        const CraftEntity cur = entities[static_cast<usize>(ent_idx)];
        if (cur.smart->prefab_path.empty()) return;
        const std::filesystem::path abs = asset_vfs_.root() / std::filesystem::path(cur.smart->prefab_path);
        const Vec3 keep_pos = cur.position;
        const f32 keep_yaw = cur.rotation_deg.y;
        delete_entity(ent_idx, world);
        (void)spawn_smart_actor_from_file(abs, keep_pos, keep_yaw, world);
        toast("Reverted Smart Actor to prefab defaults");
    }

    // One-click starter spawn right in front of the camera (also ensures disk .nova.prefab.json exists!)
    void spawn_starter_smart_actor(SmartActorRole role, const Vec3& pos, f32 yaw_deg, renderer::WorldRenderer& world) {
        ensure_starter_smart_actors_on_disk(world, false);
        const char* fn = "Explosive_Barrel.nova.prefab.json";
        if (role == SmartActorRole::InteractiveDoor) fn = "Interactive_Door.nova.prefab.json";
        else if (role == SmartActorRole::TacticalCover) fn = "Tactical_Cover_Barrier.nova.prefab.json";
        else if (role == SmartActorRole::SecurityTurret) fn = "Security_Turret.nova.prefab.json";
        else if (role == SmartActorRole::KeypadSwitch) fn = "Keypad_Switch.nova.prefab.json";
        else if (role == SmartActorRole::TriggerZone) fn = "Trigger_Zone.nova.prefab.json";
        else if (role == SmartActorRole::EnemyGuard) fn = "Enemy_Guard.nova.prefab.json";
        else if (role == SmartActorRole::MedkitPickup) fn = "Medkit_Pickup.nova.prefab.json";
        else if (role == SmartActorRole::ElevatorPlatform) fn = "Elevator_Platform.nova.prefab.json";
        const std::filesystem::path abs = asset_vfs_.root() / "Prefabs" / fn;
        if (std::filesystem::exists(abs)) {
            (void)spawn_smart_actor_from_file(abs, pos, yaw_deg, world);
        } else {
            push_undo("Spawn Smart Actor");
            CraftEntity e{};
            e.name = std::format("{}_{:02d}", smart_role_label(role), static_cast<int>(entities.size()));
            e.kind = EntityKind::Mesh;
            e.position = pos;
            e.rotation_deg.y = yaw_deg;
            configure_smart_actor_preset(e, role, world);
            e.smart->prefab_instance_id = next_prefab_instance_id_++;
            entities.push_back(std::move(e));
            select_single(static_cast<int>(entities.size()) - 1);
            physics_world_dirty_ = true;
            world.invalidate_contact_ao();
            world.invalidate_shadows();
            toast("Spawned " + std::string(smart_role_label(role)));
        }
    }

    // ---- RUNTIME GAMEPLAY ENGINE (Damage, Chain Explosions, Doors [E], Turret Scan, Cover Vault!)
    void detonate_smart_actor(int entity_idx, renderer::WorldRenderer& world, int chain_depth = 0) {
        if (entity_idx < 0 || entity_idx >= static_cast<int>(entities.size()) || chain_depth > 4) return;
        auto& e = entities[static_cast<usize>(entity_idx)];
        if (e.smart->destroyed) return;
        const Vec3 center = e.world_center();
        const f32 blast_r = std::max(2.5f, e.smart->blast_radius);
        const f32 tnt_kg  = std::max(1.0f, e.smart->blast_tnt_kg);
        const u32 gid     = e.group_id;
        if (e.smart->health > 0.0f) {
            raise_actor_event(entity_idx, gameplay::actor::ActorEvent::OnDeath); // detonated before dying (wire / graph)
        }

        e.smart->destroyed = true;
        e.smart->health = 0.0f;
        e.visible = false;
        e.has_collider = false;
        if (gid != 0u) {
            for (auto& sib : entities) {
                if (sib.group_id == gid) {
                    sib.visible = false;
                    sib.has_collider = false;
                    sib.smart->destroyed = true;
                }
            }
        }

        // Physical TNT shockwave + Real 3D GPU Navier-Stokes Fireball Plume + Fracture stress + 3D Explosion Boom!
        trigger_realistic_explosion(world, center, tnt_kg, blast_r, 2, true);
        if (fracture_bridge_) {
            fracture_sys_.apply_explosion(center, tnt_kg);
            fracture_bridge_->update();
        }
        emit_houdini_blast_plume(center, tnt_kg * 9.5f);
        (void)rigid_world_.apply_explosion(center, blast_r, tnt_kg * 135.0f, 0.36f, false);
        play_explosion_boom(center, std::clamp(tnt_kg * 0.25f, 0.8f, 2.6f));
        world.invalidate_shadows();
        world.invalidate_contact_ao();

        // Splash damage + Active Jolt Ragdoll launch for nearby Smart AI pawns!
        for (usize ai = 0; ai < ai_npcs_.size(); ++ai) {
            auto& npc = ai_npcs_[ai];
            if (!npc || !npc->brain.alive()) continue;
            const Vec3 chest = npc->sys.state.feet_pos + Vec3{0.0f, 1.15f, 0.0f};
            const f32 d = math::length(chest - center);
            if (d < blast_r) {
                const Vec3 bdir = math::normalize((chest - center) + Vec3{0.0f, 0.45f, 0.0f});
                const bool lethal = (d < blast_r * 0.65f);
                (void)ai_apply_hit(static_cast<int>(ai), lethal, center, chest, bdir);
            }
        }

        // GTA / Uncharted Chain Reaction: damage nearby destructible/explosive Smart Actors!
        std::vector<int> chain_targets;
        for (usize i = 0; i < entities.size(); ++i) {
            if (static_cast<int>(i) == entity_idx) continue;
            const auto& o = entities[i];
            if (!o.visible || !o.smart->enabled || !o.smart->destructible || o.smart->destroyed) continue;
            if (math::length(o.world_center() - center) <= blast_r * 0.88f) {
                chain_targets.push_back(static_cast<int>(i));
            }
        }
        for (int tidx : chain_targets) {
            const Vec3 tp = entities[static_cast<usize>(tidx)].world_center();
            const f32 d = math::length(tp - center);
            const f32 falloff = std::clamp(1.0f - d / std::max(blast_r, 0.1f), 0.15f, 1.0f);
            damage_smart_actor(tidx, 95.0f * falloff, tp, math::normalize(tp - center + Vec3{0, 0.2f, 0}), world, chain_depth + 1);
        }
        // Fire optional Event Wiring link on detonation (e.g. blowing up a generator unlocks a blast door!)
        // (graph-driven actors do this from their graph: OnDeath -> EmitSignal nova.wire)
        if (entity_idx >= 0 && entity_idx < static_cast<int>(entities.size()) &&
            !entities[static_cast<usize>(entity_idx)].smart->graph_driven &&
            entities[static_cast<usize>(entity_idx)].smart->link_target_guid != 0u) {
            dispatch_smart_signal(entity_idx, center, world);
        }
    }

    [[nodiscard]] int find_entity_by_guid(u64 guid) const noexcept {
        if (guid == 0u) return -1;
        // Fast path: the per-frame identity index (verified, since entities may have changed since the last sync).
        if (const auto it = entity_index_.find(guid); it != entity_index_.end() &&
            it->second < static_cast<int>(entities.size()) && entities[static_cast<usize>(it->second)].guid == guid) {
            return it->second;
        }
        for (usize i = 0; i < entities.size(); ++i) {
            if (entities[i].guid == guid) return static_cast<int>(i);
        }
        return -1;
    }

    bool link_smart_actor_to_nearest(int sender_idx) {
        if (sender_idx < 0 || sender_idx >= static_cast<int>(entities.size())) return false;
        const Vec3 sp = entities[static_cast<usize>(sender_idx)].world_center();
        const u32 sg = entities[static_cast<usize>(sender_idx)].group_id;
        int best = -1;
        f32 best_d = 1e9f;
        for (usize i = 0; i < entities.size(); ++i) {
            if (static_cast<int>(i) == sender_idx) continue;
            const auto& e = entities[i];
            if (!e.visible || e.is_static_village) continue;
            if (sg != 0u && e.group_id == sg) continue;
            const bool interesting = (e.smart->enabled && e.smart->role != SmartActorRole::TriggerZone) ||
                                     e.kind == EntityKind::PointLight;
            if (!interesting) continue;
            const f32 d = math::length(e.world_center() - sp);
            if (d < best_d) { best_d = d; best = static_cast<int>(i); }
        }
        if (best < 0) {
            toast("No nearby Smart Actor or Light found to link");
            return false;
        }
        auto& tgt = entities[static_cast<usize>(best)];
        const u64 tguid = ensure_entity_guid(tgt);
        auto& snd = entities[static_cast<usize>(sender_idx)];
        snd.smart->link_target_guid = tguid;
        if (tgt.kind == EntityKind::PointLight) snd.smart->link_action = SmartLinkAction::ToggleLight;
        else if (tgt.smart->role == SmartActorRole::InteractiveDoor) snd.smart->link_action = SmartLinkAction::UnlockAndOpen;
        else if (tgt.smart->role == SmartActorRole::ExplosiveBarrel) snd.smart->link_action = SmartLinkAction::Detonate;
        else if (tgt.smart->role == SmartActorRole::EnemyGuard) snd.smart->link_action = SmartLinkAction::SpawnAmbushAI;
        toast(std::format("Wired {} -> {} ({})", snd.name, tgt.name, smart_link_action_label(snd.smart->link_action)));
        return true;
    }

    // Fire a Lua 5.4 Smart Actor event callback (on_interact / on_damage / on_trigger_enter / on_signal / on_pickup)
    void fire_smart_actor_lua_event(CraftEntity& e, std::string_view fn_name, std::string_view arg_str,
                                    f32 arg_num, const Vec3& player_pos) {
        if (!e.script_enabled || e.script_path.empty()) return;
        const auto abs_p = resolve_script_path(e.script_path);
        if (abs_p.empty()) return;
        scripting::ScriptEntityState st{};
        st.entity_uid = ensure_entity_guid(e);
        st.name = e.name;
        st.position = e.position;
        st.rotation_deg = e.rotation_deg;
        st.scale = e.scale;
        st.visible = e.visible;
        st.light_intensity = e.light->intensity;
        st.light_range = e.light->range;
        st.light_color = e.light->color;
        if (script_engine_.fire_event(st, abs_p, fn_name, arg_str, arg_num, player_pos, ui_time_sec_)) {
            e.position = st.position;
            e.rotation_deg = st.rotation_deg;
            e.scale = st.scale;
            e.visible = st.visible;
            e.light->intensity = st.light_intensity;
            e.light->range = st.light_range;
            e.light->color = st.light_color;
            sync_group_transform(e);
        }
    }

    // 1-Click Generator: creates Assets/Scripts/<Actor>_events.lua with full Smart Actor callbacks & attaches it!
    bool create_smart_actor_event_script(int ent_idx) {
        if (ent_idx < 0 || ent_idx >= static_cast<int>(entities.size())) return false;
        auto& e = entities[static_cast<usize>(ent_idx)];
        const std::string stem = sanitize_prefab_stem(e.name) + "_events.lua";
        const std::string rel = "Scripts/" + stem;
        const std::filesystem::path abs = asset_vfs_.root() / std::filesystem::path(rel);
        std::error_code ec;
        std::filesystem::create_directories(abs.parent_path(), ec);
        if (!std::filesystem::exists(abs, ec)) {
            std::ofstream f(abs, std::ios::binary);
            if (!f) { toast("Failed to create Lua script: " + rel); return false; }
            f << "-- NOVA Smart Actor Event Script (Zero-Compile Hot-Reload)\n"
              << "-- Actor: " << e.name << "\n\n"
              << "function on_start(self)\n"
              << "    -- Runs once when Play Mode begins or after saving this file\n"
              << "end\n\n"
              << "function on_interact(self)\n"
              << "    nova.toast(\"Interacted with \" .. self.name)\n"
              << "end\n\n"
              << "function on_damage(self, dmg)\n"
              << "    nova.log(self.name .. \" took \" .. tostring(dmg) .. \" damage\")\n"
              << "end\n\n"
              << "function on_trigger_enter(self)\n"
              << "    nova.toast(\"Entered trigger: \" .. self.name)\n"
              << "end\n\n"
              << "function on_signal(self, action)\n"
              << "    nova.toast(self.name .. \" received signal: \" .. tostring(action))\n"
              << "end\n";
        }
        e.script_path = rel;
        e.script_enabled = true;
        e.script_run_in_editor = false;
        script_engine_.remove_entity(ensure_entity_guid(e));
        asset_vfs_.request_rescan();
        open_external_file(abs);
        toast("Created & attached " + rel + " (Hot-Reload ON!)");
        return true;
    }

    // 1-Click Playable Uncharted/GTA Tactical Demo Set-Piece (Locked Door + Keypad + Barrels + Cover + Guard + Turret + Medkit + Elevator!)
    void spawn_tactical_demo_setpiece(const Vec3& origin, renderer::WorldRenderer& world) {
        ensure_starter_smart_actors_on_disk(world, false);
        auto place = [&](SmartActorRole r, const Vec3& off, f32 yaw_d) -> int {
            Vec3 p = origin + off;
            p.y = ground_height_at(p.x, p.z);
            spawn_starter_smart_actor(r, p, yaw_d, world);
            return selected;
        };
        const int door_i   = place(SmartActorRole::InteractiveDoor,  { 0.0f, 0.0f,  0.0f},   0.0f);
        const int key_i    = place(SmartActorRole::KeypadSwitch,     {-1.1f, 0.0f,  0.6f},   0.0f);
        const int barrel_i = place(SmartActorRole::ExplosiveBarrel,  { 3.0f, 0.0f, -2.5f},   0.0f);
        (void)place(SmartActorRole::ExplosiveBarrel,                 { 3.9f, 0.0f, -2.2f},  25.0f);
        (void)place(SmartActorRole::TacticalCover,                   { 0.2f, 0.0f, -5.5f},   0.0f);
        (void)place(SmartActorRole::EnemyGuard,                      { 0.2f, 0.0f, -7.2f}, 180.0f);
        const int turr_i   = place(SmartActorRole::SecurityTurret,   {-3.2f, 0.0f, -5.0f},  15.0f);
        (void)place(SmartActorRole::MedkitPickup,                    {-2.6f, 0.0f,  1.2f},   0.0f);
        (void)place(SmartActorRole::ElevatorPlatform,                { 4.8f, 0.0f,  1.2f},   0.0f);

        // Wire Keypad -> Locked Door (Unlock & Open) AND Security Turret -> Explosive Barrel (1.5s Delay Detonate!)
        if (door_i >= 0 && key_i >= 0 && door_i < static_cast<int>(entities.size()) && key_i < static_cast<int>(entities.size())) {
            entities[static_cast<usize>(door_i)].smart->locked_actor = true;
            const u64 dguid = ensure_entity_guid(entities[static_cast<usize>(door_i)]);
            entities[static_cast<usize>(key_i)].smart->link_target_guid = dguid;
            entities[static_cast<usize>(key_i)].smart->link_action = SmartLinkAction::UnlockAndOpen;
        }
        if (turr_i >= 0 && barrel_i >= 0 && turr_i < static_cast<int>(entities.size()) && barrel_i < static_cast<int>(entities.size())) {
            const u64 bguid = ensure_entity_guid(entities[static_cast<usize>(barrel_i)]);
            entities[static_cast<usize>(turr_i)].smart->link_target_guid = bguid;
            entities[static_cast<usize>(turr_i)].smart->link_action = SmartLinkAction::Detonate;
            entities[static_cast<usize>(turr_i)].smart->signal_delay_sec = 2.0f;
        }
        if (key_i >= 0) select_single(key_i);
        toast("Spawned Tactical Smart Actor Set-Piece! Press [F5] to play!");
    }

    // Unreal/Frostbite Event Wiring Signal Dispatcher (supports Delay Timer + Dual Targets!)
    void execute_smart_signal_on_target(int tidx, SmartLinkAction act, const Vec3& player_feet, renderer::WorldRenderer& world) {
        if (tidx < 0 || tidx >= static_cast<int>(entities.size())) return;
        auto& tgt = entities[static_cast<usize>(tidx)];
        const Vec3 tpos = tgt.world_center();
        const u64 tgt_guid = tgt.guid; // detonate / AI spawn below can grow `entities` and invalidate `tgt`

        switch (act) {
            case SmartLinkAction::UnlockAndOpen:
                tgt.smart->locked_actor = false;
                tgt.smart->is_open = true;
                play_spatial_ping(tpos, 1.25f);
                toast("Signal: Unlocked & Opened " + tgt.name);
                break;
            case SmartLinkAction::LockAndClose:
                tgt.smart->is_open = false;
                tgt.smart->locked_actor = true;
                play_spatial_ping(tpos, 0.72f);
                toast("Signal: Closed & Locked " + tgt.name);
                break;
            case SmartLinkAction::Detonate:
                if (tgt.smart->enabled && tgt.smart->explosive && !tgt.smart->destroyed) {
                    detonate_smart_actor(tidx, world);
                } else {
                    emit_houdini_blast_plume(tpos, 32.0f);
                    play_explosion_boom(tpos, 1.2f);
                }
                break;
            case SmartLinkAction::ToggleLight:
                tgt.visible = !tgt.visible;
                world.invalidate_shadows();
                play_spatial_ping(tpos, tgt.visible ? 1.2f : 0.8f);
                break;
            case SmartLinkAction::SpawnAmbushAI: {
                const f32 yaw = math::radians(tgt.rotation_deg.y);
                (void)ai_spawn_at(world, tgt.position, yaw, false, tgt.smart->ai_pawn_asset, tgt.guid);
                (void)ai_alert_near(tgt.position, player_feet, 12.0f);
                break;
            }
            case SmartLinkAction::Toggle:
            default:
                if (tgt.kind == EntityKind::PointLight) {
                    tgt.visible = !tgt.visible;
                    world.invalidate_shadows();
                } else if (tgt.smart->role == SmartActorRole::InteractiveDoor || tgt.smart->role == SmartActorRole::ElevatorPlatform) {
                    if (tgt.smart->locked_actor) tgt.smart->locked_actor = false;
                    tgt.smart->is_open = !tgt.smart->is_open;
                } else if (tgt.smart->role == SmartActorRole::SecurityTurret) {
                    tgt.smart->locked_actor = !tgt.smart->locked_actor;
                    tgt.smart->alert_active = false;
                } else if (tgt.smart->role == SmartActorRole::ExplosiveBarrel && !tgt.smart->destroyed) {
                    detonate_smart_actor(tidx, world);
                } else if (tgt.smart->role == SmartActorRole::EnemyGuard) {
                    (void)ai_spawn_at(world, tgt.position, math::radians(tgt.rotation_deg.y), false, tgt.smart->ai_pawn_asset, tgt.guid);
                }
                play_spatial_ping(tpos, 1.12f);
                break;
        }
        const int live_idx = (tidx < static_cast<int>(entities.size()) && entities[static_cast<usize>(tidx)].guid == tgt_guid)
            ? tidx : find_entity_by_guid(tgt_guid);
        if (live_idx < 0) return;
        fire_smart_actor_lua_event(entities[static_cast<usize>(live_idx)], "on_signal", smart_link_action_label(act), 0.0f, player_feet);
    }

    // ---- Phase 2b: Event Wiring through the world EventBus (opt-in: Window > Actor Graph Wiring) -------------
    // Replaces only the wiring layer (sender -> action on linked targets). Each sender's Inspector wiring becomes
    // graph rules (nova::world::make_wire_asset); commands run here by guid, deferred in bus waves, so chain
    // reactions never recurse and never hold `entities[...]` references across calls.
    [[nodiscard]] bool wiring_on_bus() const noexcept { return actor_graph_wiring_ && !editor_mode; }

    static bool wire_command_for(SmartLinkAction act, gameplay::actor::ActorCommand& cmd, std::string& arg) {
        using gameplay::actor::ActorCommand;
        arg.clear();
        switch (act) {
            case SmartLinkAction::Toggle:        cmd = ActorCommand::Toggle; return true;
            case SmartLinkAction::UnlockAndOpen: cmd = ActorCommand::UnlockAndOpen; return true;
            case SmartLinkAction::LockAndClose:  cmd = ActorCommand::LockAndClose; return true;
            case SmartLinkAction::Detonate:      cmd = ActorCommand::Detonate; return true;
            case SmartLinkAction::ToggleLight:   cmd = ActorCommand::Toggle; arg = "light"; return true;
            case SmartLinkAction::AlertAI:       cmd = ActorCommand::AlertAI; return true;
            case SmartLinkAction::SpawnAmbushAI: cmd = ActorCommand::SpawnAmbushAI; return true;
        }
        return false;
    }

    void reset_wiring_runtime() {
        stop_all_actor_audio(); // looping actor sounds end with Play
        actor_widgets_.clear(); // widgets start from the authored UI Widget each Play
        actor_wav_cache_.clear(); // a .wav edited between sessions is reloaded
        actor_runtime_.clear();
        world_bus_.clear_pending();
        wiring_signature_.clear();
        play_actor_assets_.clear();
        play_graphs_spawned_ = false;
        player_signal_hp_ = -1.0f;
        pending_actor_spawns_.clear();
        destroyed_actor_guids_.clear();
        actor_spawned_count_ = 0u;
    }

    // Inspector wiring of a sender as a WireSpec. False when its link action has no graph command.
    [[nodiscard]] static bool wire_spec_for(const CraftEntity& snd, bool bypass_delay, nova::world::WireSpec& spec) {
        spec = {};
        if (!wire_command_for(snd.smart->link_action, spec.command, spec.arg)) return false;
        spec.delay_sec = (!bypass_delay && snd.smart->signal_delay_sec > 0.05f) ? snd.smart->signal_delay_sec : 0.0f;
        spec.to_self = (snd.smart->link_action == SmartLinkAction::AlertAI);
        spec.target_1 = snd.smart->link_target_guid;
        spec.target_2 = snd.smart->link_target_guid_2;
        return true;
    }

    [[nodiscard]] static std::string wire_signature(const nova::world::WireSpec& spec) {
        return std::format("{}|{}|{:.3f}|{}|{}|{}", static_cast<int>(spec.command), spec.arg, spec.delay_sec,
                           spec.target_1, spec.target_2, spec.to_self);
    }

    // ---- Phase C.1: authored Actor Graphs run in Play ------------------------------------------------------------
    // An actor whose behaviour was authored in Actor Studio (a .nova.actor.json, or the sidecar next to a legacy
    // prefab) is graph-driven: its graph DECIDES what happens on interact / enter / exit / spotted / damage / death /
    // pickup / spawn, and the built-in components only EXECUTE commands (door motion, turret sweep, pickups, blasts).
    // Actors without an authored graph keep the built-in role logic exactly as before.
    // Starter roles whose built-in decisions are expressed by their template graph (engine actor_templates.cpp).
    [[nodiscard]] static const char* starter_graph_template(SmartActorRole role) noexcept {
        switch (role) {
            case SmartActorRole::ExplosiveBarrel:  return "explosive_barrel";
            case SmartActorRole::InteractiveDoor:  return "interactive_door";
            case SmartActorRole::SecurityTurret:   return "security_turret";
            case SmartActorRole::KeypadSwitch:     return "keypad_switch";
            case SmartActorRole::TriggerZone:      return "trigger_zone";
            case SmartActorRole::MedkitPickup:     return "medkit_pickup";
            case SmartActorRole::ElevatorPlatform: return "elevator_platform";
            case SmartActorRole::TacticalCover:    return "tactical_cover";
            case SmartActorRole::EnemyGuard:       return "enemy_guard";
            default:                               return nullptr; // custom actors: their own .nova.actor.json
        }
    }

    // Graph an actor runs in Play: its authored file (.nova.actor.json / sidecar) if any, otherwise the starter
    // template of its role. False = no graph (built-in logic, or nothing to decide).
    [[nodiscard]] bool authored_actor_asset(const CraftEntity& e, gameplay::actor::ActorAsset& out) {
        const gameplay::actor::ActorAsset* a = play_actor_asset_cached(e);
        if (a == nullptr) return false;
        out = *a;
        return !out.graph.rules.empty();
    }

    // The actor file (or starter template) behind a Smart Actor, loaded once per Play session.
    // nullptr when it has neither. The pointer stays valid until reset_wiring_runtime().
    [[nodiscard]] const gameplay::actor::ActorAsset* play_actor_asset_cached(const CraftEntity& e) {
        std::filesystem::path src{};
        if (!e.smart->prefab_path.empty()) {
            const auto abs = asset_vfs_.root() / std::filesystem::path(e.smart->prefab_path);
            std::error_code ec;
            if (abs.filename().string().ends_with(kActorSuffix)) {
                src = abs;
            } else if (const auto side = actor_sidecar_for(abs); side != abs && std::filesystem::exists(side, ec)) {
                src = side;
            }
        }
        if (src.empty()) {
            const char* tid = starter_graph_template(e.smart->role);
            if (tid == nullptr) return nullptr;
            const std::string key = std::string("template:") + tid;
            auto it = play_actor_assets_.find(key);
            if (it == play_actor_assets_.end()) it = play_actor_assets_.emplace(key, gameplay::actor::make_actor_template(tid)).first;
            return &it->second;
        }
        const std::string key = src.generic_string();
        auto it = play_actor_assets_.find(key);
        if (it == play_actor_assets_.end()) {
            gameplay::actor::ActorAsset a{};
            if (!gameplay::actor::load_actor_file(src, a)) return nullptr;
            it = play_actor_assets_.emplace(key, std::move(a)).first;
        }
        return &it->second;
    }

    // ---- Phase D.1: Audio component slots play their real .wav in Play ----
    std::unordered_map<u64, std::vector<std::pair<std::string, audio::VoiceId>>> actor_voices_{};
    std::unordered_map<std::string, std::shared_ptr<audio::AudioClip>> actor_wav_cache_{};

    // Loads (once) a slot's .wav; a relative path is relative to the project's Assets folder.
    // A file that fails to load is cached as nullptr and reported once.
    std::shared_ptr<audio::AudioClip> actor_wav_clip(const std::string& asset_path) {
        if (auto it = actor_wav_cache_.find(asset_path); it != actor_wav_cache_.end()) return it->second;
        std::filesystem::path p(asset_path);
        if (!p.is_absolute()) p = asset_vfs_.root() / p;
        std::shared_ptr<audio::AudioClip> clip = load_wav_clip(p);
        if (clip && clip->frame_count() == 0) clip.reset();
        if (!clip) toast("Actor sound not found or not a readable .wav/.ogg: " + asset_path + " (using built-in sound)");
        actor_wav_cache_[asset_path] = clip;
        return clip;
    }

    // Plays a Smart Actor's Audio slot from its .wav file at `pos`. Returns false when the slot is missing,
    // names a built-in synth key, or its file cannot be loaded: the caller then plays the built-in sound.
    bool play_actor_audio_slot(const CraftEntity& e, std::string_view slot_name, const Vec3& pos) {
        const gameplay::actor::ActorAsset* asset = play_actor_asset_cached(e);
        if (asset == nullptr || !asset->audio) return false;
        const gameplay::actor::AudioSlot* s = gameplay::actor::find_audio_slot(*asset->audio, slot_name);
        if (s == nullptr || !gameplay::actor::is_audio_file_path(s->asset_path)) return false;
        std::shared_ptr<audio::AudioClip> clip = actor_wav_clip(s->asset_path);
        if (!clip) return false;
        if (!sfx_enabled_) return true; // sound muted: handled, silently
        audio::AudioSource src{};
        src.position = pos;
        src.gain = std::clamp(audio_gain * s->volume, 0.0f, 2.5f);
        src.pitch = std::clamp(s->pitch, 0.25f, 4.0f);
        src.reference_distance = 2.0f;
        src.max_distance = 80.0f;
        src.looping = gameplay::actor::audio_slot_loops(slot_name);
        if (!s->bus.empty() && !audio::parse_audio_bus(s->bus, src.bus)) src.bus = audio::AudioBus::Sfx;
        const audio::VoiceId v = audio_world_.play(clip, src);
        if (v.valid() && e.guid != 0u) {
            auto& list = actor_voices_[e.guid];
            if (list.size() >= 16u) list.erase(list.begin()); // one-shots that ended long ago
            list.emplace_back(std::string(slot_name), v);
        }
        return true;
    }

    // StopSound: stops the actor's voices of one slot, or all of them when `slot_name` is empty.
    void stop_actor_audio(u64 guid, std::string_view slot_name) {
        auto it = actor_voices_.find(guid);
        if (it == actor_voices_.end()) return;
        std::erase_if(it->second, [&](const std::pair<std::string, audio::VoiceId>& sv) {
            if (!slot_name.empty() && sv.first != slot_name) return false;
            (void)audio_world_.stop(sv.second);
            return true;
        });
        if (it->second.empty()) actor_voices_.erase(it);
    }

    void stop_all_actor_audio() {
        for (auto& [guid, list] : actor_voices_) {
            for (const auto& sv : list) (void)audio_world_.stop(sv.second);
        }
        actor_voices_.clear();
    }

    // ---- Phase D.3: UI Widget component drives the Play HUD (prompt, HP bar, alert badge, label) ----
    std::unordered_map<u64, gameplay::actor::ActorWidgetState> actor_widgets_{};

    // Widgets of a graph-driven actor that has a UI Widget component (created from it on first use), or
    // nullptr: the actor then keeps the built-in HUD rules.
    gameplay::actor::ActorWidgetState* actor_widget_state(const CraftEntity& e) {
        if (!e.smart->graph_driven || e.guid == 0u) return nullptr;
        if (auto it = actor_widgets_.find(e.guid); it != actor_widgets_.end()) return &it->second;
        const gameplay::actor::ActorAsset* a = play_actor_asset_cached(e);
        if (a == nullptr || !a->ui_widget) return nullptr;
        return &actor_widgets_.emplace(e.guid, gameplay::actor::ActorWidgetState::from(*a->ui_widget)).first->second;
    }

    // Spawns one built-in VFX preset at `pos`. `scale` multiplies its size and energy (Actor Studio slot scale).
    void emit_actor_vfx_preset(gameplay::actor::VfxPreset p, const Vec3& pos, f32 scale) noexcept {
        using gameplay::actor::VfxPreset;
        const f32 k = std::clamp(scale, 0.1f, 4.0f);
        switch (p) {
            case VfxPreset::CrackBurst: emit_houdini_crack_burst(pos, 0.06f * k, 900.0f * k); break;
            case VfxPreset::TntPlume: emit_houdini_blast_plume(pos, 32.0f * k); break;
            case VfxPreset::DebrisBurst: emit_houdini_crack_burst(pos, 0.22f * k, 2200.0f * k); break;
            case VfxPreset::GroundSlam: emit_houdini_ground_slam(pos, 1.5f * k); break;
            case VfxPreset::DustPuff: {
                const Vec3 tint{0.72f, 0.71f, 0.68f};
                for (u32 i = 0; i < 3u; ++i) {
                    const Vec3 jit{houdini_range(-0.25f, 0.25f) * k, houdini_range(0.0f, 0.2f) * k, houdini_range(-0.25f, 0.25f) * k};
                    const Vec3 vel{houdini_range(-0.5f, 0.5f), houdini_range(0.3f, 0.9f), houdini_range(-0.5f, 0.5f)};
                    spawn_houdini_dust(pos + jit, vel, 0.30f * k, houdini_range(1.1f, 1.6f) * k,
                                       houdini_range(2.4f, 3.6f), 0.42f, tint);
                }
                break;
            }
            case VfxPreset::Count: break;
        }
    }

    // PlayFX(slot) for a Smart Actor: spawns the preset its VFX slot names. Returns false when the actor has no
    // such slot or the preset is unknown: the caller then plays the built-in effect for that tag.
    bool play_actor_vfx_slot(const CraftEntity& e, std::string_view slot_name, const Vec3& pos) {
        using gameplay::actor::VfxPreset;
        const gameplay::actor::ActorAsset* asset = play_actor_asset_cached(e);
        if (asset == nullptr || !asset->vfx) return false;
        const gameplay::actor::VfxSlot* s = gameplay::actor::find_vfx_slot(*asset->vfx, slot_name);
        if (s == nullptr) return false;
        const VfxPreset p = gameplay::actor::vfx_preset_from_name(s->preset);
        if (p == VfxPreset::TntPlume && e.smart->destroyed) return true; // Detonate already made the plume
        return emit_vfx_by_name_or_path(s->preset, pos, s->scale);
    }

    // Asset an actor runs in Play: its authored graph (graph-driven actors only) plus its Inspector wiring.
    [[nodiscard]] std::shared_ptr<const gameplay::actor::ActorAsset> play_asset_for(const CraftEntity& e,
                                                                                    const nova::world::WireSpec* wire) {
        gameplay::actor::ActorAsset authored{};
        if (e.smart->graph_driven) (void)authored_actor_asset(e, authored);
        return nova::world::make_play_asset(authored, wire);
    }

    // Publishes a gameplay event to a graph-driven actor's own graph (no-op for built-in actors).
    void raise_actor_event(int idx, gameplay::actor::ActorEvent ev, std::string_view tag = {}, f32 value = 0.0f) {
        if (idx < 0 || idx >= static_cast<int>(entities.size()) || !wiring_on_bus()) return;
        const CraftEntity& e = entities[static_cast<usize>(idx)];
        if (!e.smart->graph_driven || e.guid == 0u) return;
        nova::world::Event out{};
        out.key = nova::world::actor_event_key(ev);
        out.source = e.guid;
        out.target = e.guid;
        out.tag = std::string(tag);
        out.value = value;
        out.pos = e.world_center();
        (void)world_bus_.publish(std::move(out));
    }

    // OnMoveStart when a door / elevator leaves a rest end (0 = closed, 1 = open), OnMoveEnd when it reaches one.
    void raise_motion_events(int idx, f32 t_before, f32 t_after) {
        const auto at_end = [](f32 t) { return t <= 1e-4f || t >= 1.0f - 1e-4f; };
        if (at_end(t_before) && !at_end(t_after)) raise_actor_event(idx, gameplay::actor::ActorEvent::OnMoveStart);
        else if (!at_end(t_before) && at_end(t_after)) raise_actor_event(idx, gameplay::actor::ActorEvent::OnMoveEnd);
    }

    // Once per Play session (first Play frame): spawn every authored graph, then raise OnSpawn on each of them.
    void spawn_play_actor_graphs() {
        if (play_graphs_spawned_) return;
        play_graphs_spawned_ = true;
        if (!wiring_on_bus()) return;
        ensure_wiring_bridge();
        int spawned = 0;
        for (usize i = 0; i < entities.size(); ++i) {
            if (start_actor_graph(i)) ++spawned;
        }
        // OnSpawn only after every instance exists, so an OnSpawn chain can reach any other actor.
        for (usize i = 0; i < entities.size(); ++i) {
            if (entities[i].smart->graph_driven) raise_actor_event(static_cast<int>(i), gameplay::actor::ActorEvent::OnSpawn);
        }
        if (spawned > 0) toast(std::format("Actor Graphs running: {}", spawned));
    }

    // Spawns entity i's authored Actor Graph in the runtime (no OnSpawn yet). False: not graph-driven.
    bool start_actor_graph(usize i) {
        CraftEntity& e = entities[i];
        e.smart->graph_driven = false;
        if (!e.smart->enabled) return false;
        gameplay::actor::ActorAsset authored{};
        if (!authored_actor_asset(e, authored)) return false;
        e.smart->graph_driven = true;
        const u64 sid = ensure_entity_guid(e);
        nova::world::WireSpec spec{};
        const bool has_wire = wire_spec_for(e, false, spec);
        (void)actor_runtime_.spawn(sid, nova::world::make_play_asset(authored, has_wire ? &spec : nullptr),
                                   e.smart->link_target_guid, e.smart->link_target_guid_2);
        if (has_wire) wiring_signature_[sid] = wire_signature(spec);
        return true;
    }

    void ensure_wiring_bridge() {
        if (wiring_bridge_ready_) return;
        wiring_bridge_ready_ = true;
        using gameplay::actor::ActorCommand;
        // Level variables changed by graphs (SetVar / AddVar) show up in Lua nova.get_var too (Phase F.3).
        actor_runtime_.set_var_listener([this](std::string_view name, f32 value) {
            if (var_bridge_busy_) return;
            var_bridge_busy_ = true;
            script_engine_.set_var(std::string(name), static_cast<f64>(value));
            var_bridge_busy_ = false;
        });
        actor_runtime_.set_trace_listener([this](const nova::world::ActorRuntime::RuleTrace& tr) {
            record_actor_rule_trace(tr);
        });
        script_engine_.callbacks().localize = [this](std::string_view key) -> std::string {
            return (key.size() > 1u && key[0] == '@') ? loc_studio_.table.resolve(key) : loc_studio_.table.lookup(key);
        };
        script_engine_.callbacks().set_locale = [this](std::string_view code) { set_active_locale(code); };
        script_engine_.callbacks().get_locale = [this]() -> std::string { return loc_studio_.table.locale(); };
        sync_loc_to_hud_and_lua();
        // Rule conditions (Health <, Is Open, Is Locked...) read the scene entity's live state.
        actor_runtime_.set_state_query([this](u64 guid, gameplay::actor::ActorStateSnapshot& s) {
            const int idx = find_entity_by_guid(guid);
            if (idx < 0) return false;
            const CraftEntity& e = entities[static_cast<usize>(idx)];
            s.health_frac = e.smart->max_health > 0.0f ? std::clamp(e.smart->health / e.smart->max_health, 0.0f, 1.0f) : 1.0f;
            s.is_open = e.smart->is_open;
            s.is_locked = e.smart->locked_actor;
            return true;
        });
        for (ActorCommand c : {ActorCommand::Toggle, ActorCommand::UnlockAndOpen, ActorCommand::LockAndClose,
                               ActorCommand::Detonate, ActorCommand::AlertAI, ActorCommand::SpawnAmbushAI,
                               ActorCommand::Open, ActorCommand::Close, ActorCommand::Lock, ActorCommand::Unlock,
                               ActorCommand::SetVisible, ActorCommand::Damage, ActorCommand::Heal,
                               ActorCommand::PlaySound, ActorCommand::StopSound, ActorCommand::PlayFX,
                               ActorCommand::SpawnAI, ActorCommand::ShowWidget, ActorCommand::HideWidget,
                               ActorCommand::SetUiText, ActorCommand::Impulse, ActorCommand::PlayClip,
                               ActorCommand::StartRagdoll, ActorCommand::RecoverRagdoll, ActorCommand::SwapMesh,
                               ActorCommand::Teleport, ActorCommand::Destroy, ActorCommand::SpawnActor,
                               ActorCommand::RunLua}) {
            (void)world_bus_.subscribe(nova::world::actor_command_key(c), nova::world::kCorePlugin,
                                       [this, c](const nova::world::Event& ev) { execute_wire_command(c, ev); });
        }
        // Phase H.1: game-flow commands act on the play-through itself, whatever the rule's target.
        for (ActorCommand c : {ActorCommand::SetCheckpoint, ActorCommand::LoadLevel, ActorCommand::WinGame,
                               ActorCommand::LoseGame, ActorCommand::SaveGame, ActorCommand::LoadGame}) {
            (void)world_bus_.subscribe(nova::world::actor_command_key(c), nova::world::kCorePlugin,
                                       [this, c](const nova::world::Event& ev) { execute_game_command(c, ev); });
        }
        // Phase I.1: music on the Music bus, whatever the rule's target.
        for (ActorCommand c : {ActorCommand::PlayMusic, ActorCommand::StopMusic}) {
            (void)world_bus_.subscribe(nova::world::actor_command_key(c), nova::world::kCorePlugin,
                                       [this, c](const nova::world::Event& ev) { execute_music_command(c, ev); });
        }
        // Emit Signal with target Player: fires the pawn Blueprint "On Signal <name>" on its next tick.
        (void)world_bus_.subscribe(nova::world::actor_event_key(gameplay::actor::ActorEvent::OnSignal),
                                   nova::world::kCorePlugin, [this](const nova::world::Event& ev) {
                                       if (ev.target == gameplay::actor::kPlayerActorGuid && !ev.tag.empty() && !editor_mode) {
                                           pawn_sys_.queue_signal(ev.tag);
                                       }
                                   });
    }

    // ---- Phase E.2: PlayClip / StartRagdoll / RecoverRagdoll / Impulse / SwapMesh on scene actors ------------
    // Push direction for Impulse / StartRagdoll: away from the sending actor, else away from the player.
    [[nodiscard]] Vec3 actor_push_dir(const Vec3& target_pos, const nova::world::Event& ev) const {
        Vec3 from = wiring_player_feet_;
        if (ev.source != ev.target && ev.source != gameplay::actor::kPlayerActorGuid) {
            if (const int si = find_entity_by_guid(ev.source); si >= 0) from = entities[static_cast<usize>(si)].world_center();
        }
        const Vec3 d = target_pos - from;
        const f32 l = std::sqrt(d.x * d.x + d.z * d.z);
        return l > 1e-3f ? Vec3{d.x / l, 0.0f, d.z / l} : Vec3{0.0f, 0.0f, 1.0f};
    }

    // The Enemy Guard's AI pawns (spawned by OnSpawn -> SpawnAI, an ambush or a wire) play the clip,
    // fall as an alive ragdoll or get up. Value = seconds before getting up (StartRagdoll; 0 = the Ragdoll
    // component's Recover After, which 0 means "until RecoverRagdoll").
    void run_actor_pawn_command(const CraftEntity& t, gameplay::actor::ActorCommand c, const nova::world::Event& ev) {
        using gameplay::actor::ActorCommand;
        int hit = 0;
        if (c == ActorCommand::PlayClip) {
            gameplay::AnimSlot slot{};
            const bool is_slot = gameplay::anim_slot_from_name(ev.tag, slot);
            hit = ai_for_owned(t.guid, [&](AiNpc& n) {
                if (n.knock_t >= 0.0f) return;
                if (is_slot) n.sys.animator.trigger_slot_override(slot, 0.12f, 1.0f);
                else if (!ev.tag.empty()) n.sys.animator.transition_to_state(ev.tag);
            });
        } else if (c == ActorCommand::StartRagdoll) {
            f32 muscle = 0.35f, recover = 0.0f;
            if (const auto* a = play_actor_asset_cached(t); a != nullptr && a->ragdoll.has_value()) {
                muscle = a->ragdoll->muscle_strength;
                recover = a->ragdoll->recover_after_sec;
            }
            if (ev.value > 0.0f) recover = ev.value;
            hit = ai_for_owned(t.guid, [&](AiNpc& n) {
                ai_knock_down(n, actor_push_dir(n.sys.state.feet_pos, ev), muscle, recover);
            });
        } else {
            hit = ai_for_owned(t.guid, [&](AiNpc& n) { ai_recover_knockdown(n); });
        }
        if (hit == 0) {
            toast(std::format("{}: {} needs a living AI pawn spawned by this actor (Enemy Guard)", t.name,
                              gameplay::actor::actor_command_name(c)));
        }
    }

    // Impulse: value = speed change in m/s (default 6), away from the sender, slightly upward. A Dynamic physics
    // body is pushed; an Enemy Guard pushes its pawns (a knocked-down ragdoll gets the push in the chest).
    void apply_actor_impulse(int idx, const nova::world::Event& ev) {
        CraftEntity& t = entities[static_cast<usize>(idx)];
        const f32 speed = ev.value > 0.0f ? ev.value : 6.0f;
        const int pawns = ai_for_owned(t.guid, [&](AiNpc& n) {
            const Vec3 dir = actor_push_dir(n.sys.state.feet_pos, ev);
            if (n.knock_t >= 0.0f && n.ragdoll) {
                n.ragdoll->apply_impulse_center(physics::RagdollPart::Chest, (dir + Vec3{0.0f, 0.4f, 0.0f}) * (speed * 12.0f));
            } else {
                gameplay::PawnController::add_impulse(dir * speed + Vec3{0.0f, speed * 0.4f, 0.0f}, n.sys.state);
            }
        });
        if (pawns > 0) return;
        if (t.phys.body_type != physics::BodyType::Dynamic) {
            toast(std::format("{}: Impulse needs Physics > Body Type = Dynamic", t.name));
            return;
        }
        if (t.phys.body_id == physics::kInvalidBody) rebuild_rigid_body_world();
        const physics::RigidBody* b = rigid_world_.get_body(t.phys.body_id);
        if (b == nullptr) return;
        const Vec3 dir = actor_push_dir(t.world_center(), ev);
        rigid_world_.apply_impulse(t.phys.body_id, (dir + Vec3{0.0f, 0.45f, 0.0f}) * (speed * b->mass));
    }

    // Built-in meshes SwapMesh accepts (assign_mesh_from_tag names).
    static constexpr std::array<std::string_view, 21> kSwapMeshTags{
        "smart_barrel", "smart_door", "smart_cover", "smart_turret", "smart_keypad", "smart_trigger", "smart_guard",
        "smart_medkit", "smart_elevator", "crate", "wall_blk", "pillar", "boulder", "slab", "moss", "plaster",
        "plane", "sphere", "light", "cine_cam", "player_pawn"};

    // SwapMesh <tag>: shows another built-in mesh (e.g. a broken crate -> "slab"). Play restores the original
    // on Stop. The collider keeps its shape until physics is rebuilt.
    void swap_actor_mesh(CraftEntity& t, std::string_view tag) {
        if (wiring_world_ == nullptr) return;
        if (std::find(kSwapMeshTags.begin(), kSwapMeshTags.end(), tag) == kSwapMeshTags.end()) {
            toast(std::format("{}: SwapMesh '{}' unknown (try crate, slab, boulder, sphere, smart_barrel ...)", t.name, tag));
            return;
        }
        assign_mesh_from_tag(t, std::string(tag), *wiring_world_);
        wiring_world_->invalidate_shadows();
    }

    // Pawn audio cue by a short name used in actor rules (PlaySound -> Player): jump, land, land_hard, crouch,
    // stand, slide, fire, reload, melee, interact, camera, hurt, custom0, custom1, footstep.
    [[nodiscard]] static bool pawn_cue_from_name(std::string_view n, gameplay::PawnAudioCue& out) noexcept {
        using gameplay::PawnAudioCue;
        struct Entry { std::string_view name; PawnAudioCue cue; };
        static constexpr Entry kCues[] = {
            {"jump", PawnAudioCue::Jump},       {"land", PawnAudioCue::LandSoft},     {"land_hard", PawnAudioCue::LandHard},
            {"crouch", PawnAudioCue::CrouchDown}, {"stand", PawnAudioCue::StandUp},   {"slide", PawnAudioCue::Slide},
            {"fire", PawnAudioCue::Fire},       {"reload", PawnAudioCue::Reload},     {"melee", PawnAudioCue::Melee},
            {"interact", PawnAudioCue::Interact}, {"camera", PawnAudioCue::CameraSwitch}, {"hurt", PawnAudioCue::Hurt},
            {"custom0", PawnAudioCue::Custom0}, {"custom1", PawnAudioCue::Custom1},   {"footstep", PawnAudioCue::FootstepLeft},
        };
        for (const Entry& e : kCues) {
            if (e.name == n) { out = e.cue; return true; }
        }
        return false;
    }

    // An actor rule with Target: Player. Runs on the pawn instead of a scene entity.
    void execute_player_command(gameplay::actor::ActorCommand c, const nova::world::Event& ev) {
        using gameplay::actor::ActorCommand;
        auto& st = pawn_sys_.state;
        const Vec3 feet = st.feet_pos;
        const Vec3 chest = feet + Vec3{0.0f, 1.2f, 0.0f};
        // Direction from the sending actor to the player (horizontal), for pushes and death ragdolls.
        Vec3 away{0.0f, 0.0f, 1.0f};
        if (const int si = find_entity_by_guid(ev.source); si >= 0) {
            const Vec3 d = feet - entities[static_cast<usize>(si)].world_center();
            if (d.x * d.x + d.z * d.z > 1e-4f) away = math::normalize(Vec3{d.x, 0.0f, d.z});
        }
        switch (c) {
            case ActorCommand::Damage: {
                if (player_dead()) return;
                const f32 dmg = ev.value > 0.0f ? ev.value : 25.0f;
                st.health = std::max(0.0f, st.health - dmg);
                if (st.health <= 0.0f && wiring_world_ != nullptr) player_killed(*wiring_world_, away);
                return;
            }
            case ActorCommand::Heal:
                if (player_dead()) return;
                st.health = std::min(st.max_health, st.health + (ev.value > 0.0f ? ev.value : 25.0f));
                return;
            case ActorCommand::Impulse: {
                if (player_dead()) return;
                const f32 power = ev.value > 0.0f ? ev.value : 8.0f; // m/s
                gameplay::PawnController::add_impulse(away * power + Vec3{0.0f, power * 0.55f, 0.0f}, st);
                return;
            }
            case ActorCommand::PlaySound: {
                gameplay::PawnAudioCue cue{};
                if (pawn_cue_from_name(ev.tag, cue)) {
                    const usize ci = static_cast<usize>(cue);
                    gameplay::PawnAudioEvent a{};
                    a.cue = cue;
                    a.position = chest;
                    a.volume = pawn_sys_.audio.master_volume * pawn_sys_.audio.cue_volumes[ci];
                    a.custom_wav_path = pawn_sys_.audio.wav_paths[ci];
                    dispatch_pawn_audio_events({a});
                } else if (ev.tag == "explode") {
                    play_explosion_boom(chest, 1.0f);
                } else {
                    play_spatial_ping(chest, 1.2f);
                }
                return;
            }
            case ActorCommand::PlayClip: {
                gameplay::AnimSlot slot{};
                if (gameplay::anim_slot_from_name(ev.tag, slot)) {
                    pawn_sys_.animator.trigger_slot_override(slot, 0.12f, 1.0f);
                } else if (!ev.tag.empty()) {
                    pawn_sys_.animator.transition_to_state(ev.tag);
                }
                return;
            }
            case ActorCommand::PlayFX: {
                if (!emit_vfx_by_name_or_path(ev.tag, feet, 1.0f)) {
                    emit_actor_vfx_preset(gameplay::actor::VfxPreset::DustPuff, feet, 1.0f);
                }
                return;
            }
            case ActorCommand::Teleport: {
                Vec3 to{};
                if (!actor_place_from(ev, to)) return;
                st.feet_pos = to;
                st.velocity = {};
                requested_cam_pos = to;
                camera_reset_requested = true;
                if (wiring_world_ != nullptr) wiring_world_->invalidate_shadows();
                return;
            }
            case ActorCommand::SpawnActor:
                queue_actor_spawn(ev.tag, feet);
                return;
            default:
                toast(std::format("'{}' can't target the Player (use Damage, Heal, Impulse, Teleport, Spawn Actor, Play Clip, Play Sound, Play FX, Emit Signal)",
                                  gameplay::actor::actor_command_name(c)));
                return;
        }
    }

    // Once per Play frame after the pawn ticked: the player's own events reach every running actor graph as
    // OnSignal (player.jump, player.land, player.fire, player.reload, player.interact, player.hurt with the
    // damage, player.death, player.respawn). Actor rules pick them up with When On Signal + Tag.
    void broadcast_player_signals(const gameplay::PawnSystem& p) {
        if (!wiring_on_bus() || editor_mode) return;
        namespace A = gameplay::actor;
        const auto send = [&](std::string_view tag, f32 value) {
            (void)actor_runtime_.broadcast(A::ActorEvent::OnSignal, tag, value, p.state.feet_pos, A::kPlayerActorGuid);
        };
        const auto& s = p.state;
        if (s.ev_jumped) send(A::kPlayerSignalJump, 0.0f);
        if (s.ev_landed) send(A::kPlayerSignalLand, 0.0f);
        if (s.ev_fired) send(A::kPlayerSignalFire, 0.0f);
        if (s.ev_reloaded) send(A::kPlayerSignalReload, 0.0f);
        if (s.ev_interacted) send(A::kPlayerSignalInteract, 0.0f);
        const f32 hp = s.health;
        if (player_signal_hp_ >= 0.0f) {
            if (hp < player_signal_hp_ - 1e-3f && player_signal_hp_ > 0.0f) send(A::kPlayerSignalHurt, player_signal_hp_ - hp);
            if (hp <= 0.0f && player_signal_hp_ > 0.0f) send(A::kPlayerSignalDeath, 0.0f);
            if (hp > 0.0f && player_signal_hp_ <= 0.0f) send(A::kPlayerSignalRespawn, 0.0f);
        }
        player_signal_hp_ = hp;
    }

    // HUD bridge: data-nova-text / data-nova-bar ids "var.<name>" read the level variables (SetVar / AddVar).
    bool level_var_ui_value(std::string_view id, f32& out) const {
        if (!id.starts_with("var.") || id.size() <= 4) return false;
        out = actor_runtime_.var(id.substr(4));
        return true;
    }
    bool level_var_ui_text(std::string_view id, std::string& out) const {
        f32 v = 0.0f;
        if (!level_var_ui_value(id, v)) return false;
        out = (std::abs(v - std::round(v)) < 1e-4f) ? std::format("{}", static_cast<long long>(std::llround(v)))
                                                     : std::format("{:.2f}", v);
        return true;
    }

    // A pawn Blueprint "Send Signal to World" node: every running actor rule "When On Signal <name>" fires.
    void broadcast_player_blueprint_signal(std::string_view name, f32 value, const Vec3& pos) {
        if (!wiring_on_bus() || editor_mode || name.empty()) return;
        (void)actor_runtime_.broadcast(gameplay::actor::ActorEvent::OnSignal, name, value, pos,
                                       gameplay::actor::kPlayerActorGuid);
    }

    // Component-side execution of graph commands that have no legacy wiring equivalent, plus self-addressed
    // Toggle (an actor toggling itself respects its lock; a wire from a keypad still unlocks, as before).
    // Returns true when handled. PlayClip / Ragdoll / SwapMesh / Impulse arrive in later phases.
    // PlaySound plays the actor's Audio slot file (.wav) when it has one, else the built-in synth sound.
    // ---- Phase F.2: Teleport / Destroy / Spawn Actor ----------------------------------------------------------
    struct PendingActorSpawn {
        std::string name;
        Vec3 pos{};
    };
    std::vector<PendingActorSpawn> pending_actor_spawns_{};
    std::unordered_set<u64> destroyed_actor_guids_{}; // Destroyed this Play session: later commands to them are dropped
    u32 actor_spawned_count_ = 0u;
    static constexpr u32 kMaxSpawnedActors = 256u;

    // A visible actor with this exact name first, else any actor with it, else -1.
    [[nodiscard]] int find_entity_by_name(std::string_view name) const noexcept {
        if (name.empty()) return -1;
        int hidden = -1;
        for (usize i = 0; i < entities.size(); ++i) {
            if (entities[i].name != name) continue;
            if (entities[i].visible) return static_cast<int>(i);
            if (hidden < 0) hidden = static_cast<int>(i);
        }
        return hidden;
    }

    // Teleport destination: the actor named in Arg, else the sending actor (or the player when it sent the event).
    [[nodiscard]] bool actor_place_from(const nova::world::Event& ev, Vec3& out) {
        if (!ev.tag.empty()) {
            const int ni = find_entity_by_name(ev.tag);
            if (ni < 0) {
                toast(std::format("Teleport: no actor named '{}'", ev.tag));
                return false;
            }
            out = entities[static_cast<usize>(ni)].position;
            return true;
        }
        if (ev.source == gameplay::actor::kPlayerActorGuid) {
            out = pawn_sys_.state.feet_pos;
            return true;
        }
        if (const int si = find_entity_by_guid(ev.source); si >= 0) {
            out = entities[static_cast<usize>(si)].position;
            return true;
        }
        return false;
    }

    void teleport_entity(int idx, const Vec3& to) {
        CraftEntity& t = entities[static_cast<usize>(idx)];
        t.position = to;
        if (t.phys.body_id != physics::kInvalidBody) {
            rigid_world_.set_body_transform(t.phys.body_id, to, t.orientation(), true);
        }
        if (wiring_world_ != nullptr) {
            wiring_world_->invalidate_shadows();
            wiring_world_->invalidate_contact_ao();
        }
    }

    // Removes the actor from the running game: hidden, no collision, no graph, no sounds. Stop restores it.
    void destroy_actor(int idx) {
        CraftEntity& t = entities[static_cast<usize>(idx)];
        const u64 guid = t.guid;
        t.visible = false;
        t.has_collider = false;
        t.smart->enabled = false;
        t.smart->graph_driven = false;
        if (t.phys.body_id != physics::kInvalidBody) {
            rigid_world_.destroy_body(t.phys.body_id);
            t.phys.body_id = physics::kInvalidBody;
        }
        if (guid != 0u) {
            destroyed_actor_guids_.insert(guid);
            stop_actor_audio(guid, {});
            actor_widgets_.erase(guid);
            wiring_signature_.erase(guid);
            (void)actor_runtime_.despawn(guid);
        }
        if (wiring_world_ != nullptr) {
            wiring_world_->invalidate_shadows();
            wiring_world_->invalidate_contact_ao();
        }
    }

    // Spawn Actor: copies are made after the bus dispatch (pump_wiring_bus), never inside a command handler.
    void queue_actor_spawn(std::string_view name, const Vec3& pos) {
        if (name.empty()) {
            toast("Spawn Actor: write the name of the actor to copy in Arg");
            return;
        }
        pending_actor_spawns_.push_back({std::string(name), pos});
    }

    [[nodiscard]] static bool actor_kind_spawnable(const CraftEntity& e) noexcept {
        if (e.is_static_village || e.poly_mesh.has_value()) return false;
        switch (e.kind) {
            case EntityKind::Terrain: case EntityKind::Cloth: case EntityKind::PlayerPawn: case EntityKind::Water:
            case EntityKind::RigidEmitter: case EntityKind::Disintegrator: case EntityKind::GridBox:
                return false;
            default:
                return true;
        }
    }

    void process_actor_spawns() {
        if (pending_actor_spawns_.empty()) return;
        std::vector<PendingActorSpawn> reqs = std::move(pending_actor_spawns_);
        pending_actor_spawns_.clear();
        bool any = false;
        for (const PendingActorSpawn& r : reqs) {
            if (actor_spawned_count_ >= kMaxSpawnedActors) {
                toast(std::format("Spawn Actor: limit of {} spawned actors reached", kMaxSpawnedActors));
                break;
            }
            const int src = find_entity_by_name(r.name);
            if (src < 0) {
                toast(std::format("Spawn Actor: no actor named '{}'", r.name));
                continue;
            }
            if (!actor_kind_spawnable(entities[static_cast<usize>(src)])) {
                toast(std::format("Spawn Actor: '{}' can't be copied in Play", r.name));
                continue;
            }
            CraftEntity copy = entities[static_cast<usize>(src)];
            copy.guid = 0u;
            copy.name = std::format("{}_{}", r.name, ++actor_spawned_count_);
            copy.position = r.pos;
            copy.visible = true;
            copy.group_id = 0u;
            copy.phys.body_id = physics::kInvalidBody;
            copy.fracture_asset_slot = ~0u;
            copy.fracture_piece_idx = ~0u;
            copy.smart->destroyed = false;
            copy.smart->health = copy.smart->max_health;
            copy.smart->is_open = false;
            copy.smart->state_t = 0.0f;
            copy.smart->rest_captured = false;
            copy.smart->alert_active = false;
            copy.smart->delay_armed = false;
            copy.smart->graph_driven = false;
            (void)ensure_entity_guid(copy);
            entities.push_back(std::move(copy));
            const usize i = entities.size() - 1u;
            if (!physics_world_dirty_) entities[i].phys.body_id = create_entity_body(i);
            if (start_actor_graph(i)) raise_actor_event(static_cast<int>(i), gameplay::actor::ActorEvent::OnSpawn);
            any = true;
        }
        if (any && wiring_world_ != nullptr) {
            wiring_world_->invalidate_shadows();
            wiring_world_->invalidate_contact_ao();
        }
    }

    // ---- Phase F.3: Lua <-> Actor Graph ------------------------------------------------------------------------
    bool var_bridge_busy_ = false; // Lua set_var <-> ActorRuntime::set_var mirror each other once, never in a loop

    // Run Lua: Arg "fn" or "fn:text" calls fn(self, text) or fn(self, value) in the actor's own script.
    // The entity is looked up again by guid afterwards: the script may have spawned or removed entities.
    bool run_actor_lua(int idx, std::string_view arg, f32 value) {
        std::string_view fn = arg, text{};
        if (const usize colon = fn.find(':'); colon != std::string_view::npos) {
            text = fn.substr(colon + 1);
            fn = fn.substr(0, colon);
        }
        CraftEntity& e = entities[static_cast<usize>(idx)];
        if (fn.empty()) {
            toast("Run Lua: write the function name in Arg (fn or fn:text)");
            return false;
        }
        if (!e.script_enabled || e.script_path.empty()) {
            toast(std::format("Run Lua: '{}' has no Lua script (Inspector > Script)", e.name));
            return false;
        }
        const auto abs_p = resolve_script_path(e.script_path);
        if (abs_p.empty()) {
            toast(std::format("Run Lua: script not found: {}", e.script_path));
            return false;
        }
        scripting::ScriptEntityState st{};
        st.entity_uid = ensure_entity_guid(e);
        st.name = e.name;
        st.position = e.position;
        st.rotation_deg = e.rotation_deg;
        st.scale = e.scale;
        st.visible = e.visible;
        st.light_intensity = e.light->intensity;
        st.light_range = e.light->range;
        st.light_color = e.light->color;
        st.health = e.smart->health;
        st.max_health = e.smart->max_health;
        const u64 guid = st.entity_uid;
        const std::string fn_s(fn);
        if (!script_engine_.fire_event(st, abs_p, fn_s, text, value, wiring_player_feet_, ui_time_sec_)) {
            const auto status = script_engine_.status_of(guid);
            toast(status.has_error ? std::format("Run Lua: {}", status.last_error)
                                   : std::format("Run Lua: no function {}(self) in {}", fn_s, e.script_path));
            return false;
        }
        const int now = find_entity_by_guid(guid);
        if (now < 0) return true;
        CraftEntity& w = entities[static_cast<usize>(now)];
        w.position = st.position;
        w.rotation_deg = st.rotation_deg;
        w.scale = st.scale;
        w.visible = st.visible;
        w.light->intensity = st.light_intensity;
        w.light->range = st.light_range;
        w.light->color = st.light_color;
        sync_group_transform(w);
        if (w.phys.body_id != physics::kInvalidBody) {
            rigid_world_.set_body_transform(w.phys.body_id, w.position, w.orientation(), false);
        }
        return true;
    }

    // nova.signal(actor, tag, value) / nova.broadcast(tag, value): On Signal into the running Actor Graphs.
    bool lua_actor_signal(u64 uid, std::string_view name, std::string_view tag, f32 value) {
        if (editor_mode || !wiring_on_bus()) return false;
        ensure_wiring_bridge();
        if (uid == 0u && name.empty()) {
            return actor_runtime_.broadcast(gameplay::actor::ActorEvent::OnSignal, tag, value, wiring_player_feet_,
                                           script_engine_.current_entity_uid()) > 0u;
        }
        const int idx = find_entity_for_script(uid, name);
        if (idx < 0 || !entities[static_cast<usize>(idx)].smart->graph_driven) return false;
        raise_actor_event(idx, gameplay::actor::ActorEvent::OnSignal, tag, value);
        return true;
    }

    bool execute_graph_command(int idx, gameplay::actor::ActorCommand c, const nova::world::Event& ev) {
        using gameplay::actor::ActorCommand;
        CraftEntity& t = entities[static_cast<usize>(idx)];
        const Vec3 pos = t.world_center();
        const bool motion = t.smart->role == SmartActorRole::InteractiveDoor || t.smart->role == SmartActorRole::ElevatorPlatform;
        switch (c) {
            case ActorCommand::Toggle:
                if (ev.source != ev.target || !motion) return false; // legacy wire semantics
                if (t.smart->locked_actor) {
                    play_spatial_ping(pos, 0.55f);
                    toast(t.name + " is locked");
                } else {
                    t.smart->is_open = !t.smart->is_open;
                }
                return true;
            case ActorCommand::Open:
                if (!t.smart->locked_actor) t.smart->is_open = true;
                return true;
            case ActorCommand::Close:
                t.smart->is_open = false;
                return true;
            case ActorCommand::Lock:
                t.smart->locked_actor = true;
                return true;
            case ActorCommand::Unlock:
                t.smart->locked_actor = false;
                return true;
            case ActorCommand::SetVisible:
                t.visible = ev.value > 0.5f;
                if (wiring_world_) wiring_world_->invalidate_shadows();
                return true;
            case ActorCommand::Damage:
                if (wiring_world_) {
                    (void)damage_smart_actor(idx, ev.value > 0.0f ? ev.value : 25.0f, pos, {0.0f, 1.0f, 0.0f}, *wiring_world_);
                }
                return true;
            case ActorCommand::Heal:
                t.smart->health = std::min(t.smart->max_health, t.smart->health + std::max(ev.value, 0.0f));
                return true;
            case ActorCommand::PlaySound: {
                if (t.smart->destroyed && ev.tag == "explode") return true; // Detonate already played the boom
                if (play_actor_audio_slot(t, ev.tag, pos)) return true;    // slot with a real .wav
                f32 gain = 1.0f;
                if (ev.tag == "open") gain = 1.12f;
                else if (ev.tag == "close") gain = 0.86f;
                else if (ev.tag == "alert") gain = 1.55f;
                else if (ev.tag == "interact") gain = 1.38f;
                else if (ev.tag == "pickup") gain = 1.48f;
                else if (ev.tag == "hit") gain = 0.9f;
                if (ev.tag == "explode") play_explosion_boom(pos, 1.2f);
                else play_spatial_ping(pos, gain);
                return true;
            }
            case ActorCommand::StopSound:
                stop_actor_audio(t.guid, ev.tag);
                return true;
            case ActorCommand::ShowWidget:
            case ActorCommand::HideWidget:
                if (auto* w = actor_widget_state(t)) {
                    if (!w->set_shown(ev.tag, c == ActorCommand::ShowWidget)) {
                        toast(std::format("{}: unknown widget '{}' (use hp, prompt, alert, label)", t.name, ev.tag));
                    }
                }
                return true; // no UI Widget component: nothing to show
            case ActorCommand::SetUiText:
                if (auto* w = actor_widget_state(t)) w->set_text(loc_studio_.table.resolve(ev.tag));
                return true;
            case ActorCommand::SpawnAI:
                // An ambush-held guard waits for its Trigger Zone (SpawnAmbushAI), exactly like the built-in spawner.
                if (t.visible && !guard_is_ambush_held(t) && wiring_world_ != nullptr) {
                    (void)ai_spawn_at(*wiring_world_, t.position, math::radians(t.rotation_deg.y), true, t.smart->ai_pawn_asset, t.guid);
                }
                return true;
            case ActorCommand::PlayClip:
            case ActorCommand::StartRagdoll:
            case ActorCommand::RecoverRagdoll:
                run_actor_pawn_command(t, c, ev);
                return true;
            case ActorCommand::Impulse:
                apply_actor_impulse(idx, ev);
                return true;
            case ActorCommand::SwapMesh:
                swap_actor_mesh(t, ev.tag);
                return true;
            case ActorCommand::PlayFX:
                if (play_actor_vfx_slot(t, ev.tag, pos)) return true; // the actor's own VFX slot
                if (ev.tag == "blast") {
                    if (!t.smart->destroyed) emit_houdini_blast_plume(pos, 32.0f); // Detonate already made the plume
                } else if (ev.tag == "debris") {
                    emit_houdini_crack_burst(pos, 0.22f, 2200.0f); // destroyed cover / prop breaking apart
                } else {
                    emit_houdini_crack_burst(pos, 0.06f, 900.0f);
                }
                return true;
            case ActorCommand::Teleport: {
                Vec3 to{};
                if (actor_place_from(ev, to)) teleport_entity(idx, to);
                return true;
            }
            case ActorCommand::Destroy:
                destroy_actor(idx);
                return true;
            case ActorCommand::SpawnActor:
                queue_actor_spawn(ev.tag, t.position);
                return true;
            case ActorCommand::RunLua:
                (void)run_actor_lua(idx, ev.tag, ev.value);
                return true;
            default:
                return false;
        }
    }

    void execute_wire_command(gameplay::actor::ActorCommand c, const nova::world::Event& ev) {
        using gameplay::actor::ActorCommand;
        if (wiring_world_ == nullptr || editor_mode) return;
        if (ev.target == gameplay::actor::kPlayerActorGuid) {
            execute_player_command(c, ev);
            return;
        }
        if (destroyed_actor_guids_.contains(ev.target)) return; // Destroyed earlier this Play session
        const int idx = find_entity_by_guid(ev.target);
        if (idx < 0) return; // target deleted since the wire fired
        if (c == ActorCommand::AlertAI) {
            const Vec3 pos = entities[static_cast<usize>(idx)].world_center();
            const int alerted = ai_alert_near(pos, wiring_player_feet_, ev.value > 0.0f ? ev.value : 45.0f);
            play_spatial_ping(pos, 1.6f);
            if (alerted > 0) toast(std::format("ALARM! {} Guard(s) alerted!", alerted));
            return;
        }
        if (execute_graph_command(idx, c, ev)) return;
        SmartLinkAction act = SmartLinkAction::Toggle;
        switch (c) {
            case ActorCommand::UnlockAndOpen: act = SmartLinkAction::UnlockAndOpen; break;
            case ActorCommand::LockAndClose:  act = SmartLinkAction::LockAndClose; break;
            case ActorCommand::Detonate:      act = SmartLinkAction::Detonate; break;
            case ActorCommand::SpawnAmbushAI: act = SmartLinkAction::SpawnAmbushAI; break;
            case ActorCommand::Toggle:        act = (ev.tag == "light") ? SmartLinkAction::ToggleLight : SmartLinkAction::Toggle; break;
            default: return;
        }
        execute_smart_signal_on_target(idx, act, wiring_player_feet_, *wiring_world_);
    }

    // Same contract as the legacy path in dispatch_smart_signal: one armed delay at a time, same ping/toast.
    void fire_wire_on_bus(int sender_idx, const Vec3& player_feet, renderer::WorldRenderer& world, bool bypass_delay) {
        ensure_wiring_bridge();
        wiring_world_ = &world;
        wiring_player_feet_ = player_feet;
        auto& snd = entities[static_cast<usize>(sender_idx)];
        const u64 sid = ensure_entity_guid(snd);
        nova::world::WireSpec spec{};
        if (!wire_spec_for(snd, bypass_delay, spec)) return;

        // Respawn only when the wiring changed (keeps an armed delay alive; picks up Inspector edits in Play).
        // Graph-driven actors keep their authored rules in the same instance (play_asset_for merges both).
        const std::string sig = wire_signature(spec);
        auto it = wiring_signature_.find(sid);
        if (it == wiring_signature_.end() || it->second != sig || !actor_runtime_.has(sid)) {
            (void)actor_runtime_.spawn(sid, play_asset_for(snd, &spec), spec.target_1, spec.target_2);
            wiring_signature_[sid] = sig;
        }
        if (spec.delay_sec > 0.0f) {
            if (actor_runtime_.pending_delays(sid) > 0u) return; // already armed
            play_spatial_ping(snd.world_center(), 1.45f);
            toast(std::format("Signal Armed ({:.1f}s delay)...", spec.delay_sec));
        }
        (void)world_bus_.publish(nova::world::make_wire_trigger(sid));
    }

    // Once per Play frame, after gameplay produced its signals.
    void pump_wiring_bus(f32 dt, const Vec3& player_feet, renderer::WorldRenderer& world) {
        if (!wiring_on_bus()) return;
        wiring_world_ = &world;
        wiring_player_feet_ = player_feet;
        actor_runtime_.tick(dt);
        (void)world_bus_.dispatch(8);
        if (!pending_actor_spawns_.empty()) {
            process_actor_spawns(); // copies raise OnSpawn
            (void)world_bus_.dispatch(8);
        }
    }

    void dispatch_smart_signal(int sender_idx, const Vec3& player_feet, renderer::WorldRenderer& world, bool bypass_delay = false) {
        if (sender_idx < 0 || sender_idx >= static_cast<int>(entities.size())) return;
        if (wiring_on_bus()) {
            fire_wire_on_bus(sender_idx, player_feet, world, bypass_delay);
            return;
        }
        auto& snd = entities[static_cast<usize>(sender_idx)];
        if (!bypass_delay && !editor_mode && snd.smart->signal_delay_sec > 0.05f) {
            if (!snd.smart->delay_armed) {
                snd.smart->delay_armed = true;
                snd.smart->pending_delay_t = snd.smart->signal_delay_sec;
                snd.smart->delay_player_pos = player_feet;
                play_spatial_ping(snd.world_center(), 1.45f);
                toast(std::format("Signal Armed ({:.1f}s delay)...", snd.smart->signal_delay_sec));
            }
            return;
        }
        const SmartLinkAction act = snd.smart->link_action;
        const Vec3 snd_pos = snd.world_center();
        const u64 t1 = snd.smart->link_target_guid;
        const u64 t2 = snd.smart->link_target_guid_2;

        if (act == SmartLinkAction::AlertAI) {
            const int alerted = ai_alert_near(snd_pos, player_feet, 45.0f);
            play_spatial_ping(snd_pos, 1.6f);
            if (alerted > 0) toast(std::format("ALARM! {} Guard(s) alerted!", alerted));
            return;
        }
        if (t1 != 0u) execute_smart_signal_on_target(find_entity_by_guid(t1), act, player_feet, world);
        if (t2 != 0u && t2 != t1) execute_smart_signal_on_target(find_entity_by_guid(t2), act, player_feet, world);
    }

    // Spawn real animated Smart AI Pawns for all placed Enemy_Guard Smart Actors when Play Mode starts!
    // A guard some sender (Trigger Zone, keypad...) is wired to with SpawnAmbushAI waits for that signal.
    [[nodiscard]] bool guard_is_ambush_held(const CraftEntity& g) const noexcept {
        if (g.guid == 0u) return false;
        for (const auto& s : entities) {
            if (s.smart->enabled && s.smart->link_action == SmartLinkAction::SpawnAmbushAI &&
                (s.smart->link_target_guid == g.guid || s.smart->link_target_guid_2 == g.guid)) {
                return true;
            }
        }
        return false;
    }

    void spawn_smart_actor_guards(renderer::WorldRenderer& world) {
        if (smart_guards_spawned_play_) return;
        smart_guards_spawned_play_ = true;
        int spawned = 0;
        for (auto& e : entities) {
            if (!e.smart->enabled || !e.visible) continue;
            if (e.smart->role == SmartActorRole::EnemyGuard && !e.smart->graph_driven) { // graph: OnSpawn -> SpawnAI
                // Skip EnemyGuards that are held as Ambush targets by a TriggerZone until triggered!
                const bool is_ambush_only = guard_is_ambush_held(e);
                if (!is_ambush_only) {
                    if (ai_spawn_at(world, e.position, math::radians(e.rotation_deg.y), true, e.smart->ai_pawn_asset, e.guid)) ++spawned;
                }
            }
        }
        if (spawned > 0) {
            toast(std::format("Play Mode: spawned {} Enemy Guard Smart Actor(s)", spawned));
        }
    }

    bool damage_smart_actor(int entity_idx, f32 dmg, const Vec3& hit_pos, const Vec3& hit_dir,
                            renderer::WorldRenderer& world, int chain_depth = 0) {
        if (entity_idx < 0 || entity_idx >= static_cast<int>(entities.size())) return false;
        auto& e = entities[static_cast<usize>(entity_idx)];
        if (!e.smart->enabled || !e.smart->destructible || e.smart->destroyed) return false;

        const bool was_alive = e.smart->health > 0.0f;
        e.smart->health = std::max(0.0f, e.smart->health - dmg);
        fire_smart_actor_lua_event(e, "on_damage", {}, dmg, hit_pos);
        if (e.smart->graph_driven) {
            // The graph decides the reaction (sounds, FX, detonation); this only applies the damage.
            raise_actor_event(entity_idx, gameplay::actor::ActorEvent::OnDamaged, {}, dmg);
            if (was_alive && e.smart->health <= 0.0f) {
                raise_actor_event(entity_idx, gameplay::actor::ActorEvent::OnDeath);
                if (!e.smart->explosive) { // explosive: the graph's Detonate rule (if any) destroys it
                    e.smart->destroyed = true;
                    e.visible = false;
                    e.has_collider = false;
                    world.invalidate_shadows();
                    world.invalidate_contact_ao();
                }
            }
            return true;
        }
        emit_houdini_crack_burst(hit_pos, 0.06f, 900.0f);
        play_spatial_ping(hit_pos, e.smart->explosive ? 1.15f : 0.85f);

        if (e.smart->health <= 0.0f) {
            if (e.smart->explosive) {
                detonate_smart_actor(entity_idx, world, chain_depth);
            } else {
                e.smart->destroyed = true;
                e.visible = false;
                e.has_collider = false;
                emit_houdini_crack_burst(e.world_center(), 0.22f, 2200.0f);
                world.invalidate_shadows();
                world.invalidate_contact_ao();
            }
        } else if (e.phys.body_type == physics::BodyType::Dynamic) {
            (void)apply_bullet_impulse_to_rigid_body(entity_idx, hit_pos, hit_dir, 90.0f);
        }
        return true;
    }

    void reset_smart_actors_for_editor() {
        smart_nearest_interact_idx_ = -1;
        smart_guards_spawned_play_ = false;
        smart_link_picking_active_ = false;
        for (auto& e : entities) {
            if (!e.smart->enabled) continue;
            if (e.smart->rest_captured) {
                e.position = e.smart->rest_pos;
                e.rotation_deg = e.smart->rest_rot;
                e.use_quat_rotation = false;
                e.smart->rest_captured = false;
            }
            if (e.smart->destroyed) {
                e.smart->destroyed = false;
                e.visible = true;
                e.has_collider = (e.smart->role != SmartActorRole::TriggerZone && e.smart->role != SmartActorRole::EnemyGuard);
            }
            e.smart->health = e.smart->max_health;
            e.smart->is_open = false;
            e.smart->state_t = 0.0f;
            e.smart->alert_active = false;
            e.smart->alert_cooldown = 0.0f;
            e.smart->trigger_fired = false;
            e.smart->was_inside_trigger = false;
            e.smart->delay_armed = false;
            e.smart->pending_delay_t = 0.0f;
        }
    }

    // Collect live GTA/Uncharted Tactical Cover world anchor points for Smart AI
    [[nodiscard]] std::vector<Vec3> smart_actor_cover_points() const {
        std::vector<Vec3> pts;
        for (const auto& e : entities) {
            if (!e.visible || !e.smart->enabled || e.smart->destroyed || !e.smart->ai_cover_slot) continue;
            const Vec3 c = e.world_center();
            const Vec3 f = e.forward_dir();
            const f32 off = std::max(0.65f, e.half_extents.z * std::abs(e.scale.z) + 0.55f);
            pts.push_back({c.x + f.x * off, e.position.y, c.z + f.z * off});
            pts.push_back({c.x - f.x * off, e.position.y, c.z - f.z * off});
        }
        return pts;
    }

    // Built-in actor behaviour lives in the engine (nova/world/actor_behaviors.hpp, unit-tested); these map a
    // CraftEntity's Smart Actor fields to and from its plain state.
    [[nodiscard]] static nova::world::behavior::MotionParams smart_motion_params(const CraftEntity& e) {
        nova::world::behavior::MotionParams p{};
        p.open_amount = e.smart->open_amount;
        p.open_speed = e.smart->open_speed;
        p.trigger_radius = e.smart->trigger_radius;
        p.auto_trigger = e.smart->auto_trigger;
        p.locked = e.smart->locked_actor;
        p.sliding = e.smart->door_sliding;
        return p;
    }
    [[nodiscard]] static nova::world::behavior::MotionState smart_motion_state(const CraftEntity& e) {
        return {e.smart->rest_pos, e.smart->rest_rot, e.smart->is_open, e.smart->state_t, e.smart->was_inside_trigger};
    }
    static void store_smart_motion_state(CraftEntity& e, const nova::world::behavior::MotionState& s) {
        e.smart->is_open = s.is_open;
        e.smart->state_t = s.state_t;
        e.smart->was_inside_trigger = s.was_inside;
    }

    // Per-frame Play Mode tick for all Smart Actors (Doors, Triggers, Keypads, Turrets + AI Alarm, Guard Spawns, Medkits, Elevators, Cover Vault!)
    void step_smart_actors(f32 dt, Vec3& io_player_feet, const Vec3& player_fwd,
                           bool key_e_pressed, bool key_space_pressed, Vec3& io_player_vel,
                           f32& io_player_health, f32 player_max_health,
                           renderer::WorldRenderer& world) {
        NOVA_CPU_SCOPE("smart_actors");
        namespace bh = nova::world::behavior;
        smart_nearest_interact_idx_ = -1;
        if (editor_mode) return;
        spawn_play_actor_graphs(); // first: decides which actors are graph-driven
        if (!smart_guards_spawned_play_) {
            spawn_smart_actor_guards(world);
        }
        const Vec3 player_feet = io_player_feet;
        f32 best_inter_d = 1e9f;
        const Vec3 player_eye = player_feet + Vec3{0.0f, 1.55f, 0.0f};
        std::vector<int> pending_signals;

        for (usize i = 0; i < entities.size(); ++i) {
            auto& e = entities[i];
            if (!e.smart->enabled || e.smart->destroyed) continue;
            if (!e.smart->rest_captured) {
                e.smart->rest_pos = e.position;
                e.smart->rest_rot = e.rotation_deg;
                e.smart->rest_captured = true;
            }
            // Step any armed Signal Delay countdown timer!
            if (e.smart->delay_armed) {
                e.smart->pending_delay_t -= dt;
                if (e.smart->pending_delay_t <= 0.0f) {
                    e.smart->delay_armed = false;
                    e.smart->pending_delay_t = 0.0f;
                    dispatch_smart_signal(static_cast<int>(i), e.smart->delay_player_pos, world, true);
                }
            }

            // Medkit Pickup (behaviour: engine world::behavior; Studio applies visibility + side effects)
            if (e.smart->role == SmartActorRole::MedkitPickup && e.kind != EntityKind::PointLight) {
                bh::PickupState ps{e.smart->scan_phase, e.smart->alert_cooldown};
                if (!e.visible) {
                    const bool back = bh::pickup_wait_respawn(ps, dt);
                    e.smart->alert_cooldown = ps.respawn_t;
                    if (back) {
                        e.visible = true;
                        if (e.group_id != 0u) {
                            for (auto& sib : entities) if (sib.group_id == e.group_id) sib.visible = true;
                        }
                    }
                    continue;
                }
                const bh::PickupPose pose = bh::pickup_hover(ps, dt, e.smart->rest_pos, e.smart->rest_rot.y);
                e.smart->scan_phase = ps.phase;
                e.position.y = pose.y;
                e.rotation_deg.y = pose.yaw_deg;
                e.use_quat_rotation = false;
                const Vec3 mc = e.world_center();
                const f32 md = math::length(Vec3{mc.x - player_feet.x, (mc.y - 0.5f) - player_feet.y, mc.z - player_feet.z});
                const f32 heal = bh::pickup_try_collect(ps, e.smart->max_health, e.smart->trigger_radius, md,
                                                        io_player_health, player_max_health);
                if (heal > 0.0f) {
                    e.smart->alert_cooldown = ps.respawn_t;
                    e.visible = false;
                    if (e.group_id != 0u) {
                        for (auto& sib : entities) if (sib.group_id == e.group_id) sib.visible = false;
                    }
                    if (!e.smart->graph_driven) play_spatial_ping(mc, 1.48f);
                    raise_actor_event(static_cast<int>(i), gameplay::actor::ActorEvent::OnPickup, {}, heal);
                    fire_smart_actor_lua_event(e, "on_pickup", {}, heal, player_feet);
                    toast(std::format("+{:.0f} HP — Medkit Collected ({:.0f}/{:.0f})", heal, io_player_health, player_max_health));
                    continue;
                }
            }
            if (!e.visible) continue;

            const Vec3 wc = e.world_center();
            const f32 dist = math::length(Vec3{wc.x - player_feet.x, (wc.y - 0.8f) - player_feet.y, wc.z - player_feet.z});

            // 1) Nearest Interactable Smart Actor ([E] Prompt)
            if (e.smart->interactable && dist <= std::max(1.2f, e.smart->trigger_radius) && dist < best_inter_d) {
                best_inter_d = dist;
                smart_nearest_interact_idx_ = static_cast<int>(i);
            }

            // 1b) Trigger Zone proximity volume (fires linked Event Wiring signal + Lua on_trigger_enter!)
            if (e.smart->role == SmartActorRole::TriggerZone) {
                bh::TriggerState ts{e.smart->was_inside_trigger, e.smart->trigger_fired};
                const bool was_inside = ts.was_inside;
                if (bh::step_trigger_zone(ts, e.smart->trigger_radius, e.smart->trigger_one_shot, dist)) {
                    if (e.smart->graph_driven) raise_actor_event(static_cast<int>(i), gameplay::actor::ActorEvent::OnEnter);
                    else pending_signals.push_back(static_cast<int>(i));
                    fire_smart_actor_lua_event(e, "on_trigger_enter", {}, 0.0f, player_feet);
                }
                if (was_inside && !ts.was_inside) {
                    raise_actor_event(static_cast<int>(i), gameplay::actor::ActorEvent::OnExit);
                }
                e.smart->was_inside_trigger = ts.was_inside;
                e.smart->trigger_fired = ts.fired;
            }

            // 1c) Moving Elevator Platform (smooth vertical lift + carries standing player cleanly!)
            if (e.smart->role == SmartActorRole::ElevatorPlatform) {
                const f32 hx = e.half_extents.x * std::abs(e.scale.x);
                const f32 hz = e.half_extents.z * std::abs(e.scale.z);
                const f32 top_y = e.position.y + e.half_extents.y * 2.0f * std::abs(e.scale.y);
                const bool on_plat = bh::standing_on_platform(io_player_feet, e.position, hx, hz, top_y);
                bh::MotionState ms = smart_motion_state(e);
                const f32 t_before = ms.state_t;
                const bh::ElevatorStep r = bh::step_elevator(smart_motion_params(e), ms, on_plat, dt);
                store_smart_motion_state(e, ms);
                raise_motion_events(static_cast<int>(i), t_before, ms.state_t);
                if (r.toggled && !e.smart->graph_driven) play_spatial_ping(wc, 0.92f);
                const f32 prev_y = e.position.y;
                e.position.y = r.y;
                const f32 dy = e.position.y - prev_y;
                if (std::abs(dy) > 1e-5f) {
                    if (on_plat) io_player_feet.y += dy;
                    sync_group_transform(e);
                    world.invalidate_shadows();
                }
            }

            // 2) Auto-Trigger Door Proximity
            if (e.smart->role == SmartActorRole::InteractiveDoor) {
                bh::MotionState ms = smart_motion_state(e);
                const f32 t_before = ms.state_t;
                const bh::DoorStep r = bh::step_door(smart_motion_params(e), ms, dist, dt, e.position, e.rotation_deg.y);
                store_smart_motion_state(e, ms);
                raise_motion_events(static_cast<int>(i), t_before, ms.state_t);
                if (r.toggled && !e.smart->graph_driven) play_spatial_ping(wc, e.smart->is_open ? 1.12f : 0.86f);
                if (r.moved) {
                    if (e.smart->door_sliding) {
                        e.position = r.position;
                    } else {
                        e.rotation_deg.y = r.yaw_deg;
                        e.use_quat_rotation = false;
                    }
                    sync_group_transform(e);
                    world.invalidate_shadows();
                }
            }

            // 3) Security Turret / Camera Sweep + Player Detection Cone
            if (e.smart->role == SmartActorRole::SecurityTurret && e.kind != EntityKind::PointLight) {
                bh::TurretState ts{e.smart->scan_phase, e.smart->alert_cooldown, e.smart->alert_active};
                if (!e.smart->locked_actor) { // locked_actor == hacked/disabled
                    e.rotation_deg.y = bh::turret_sweep_yaw(ts, dt, e.smart->scan_speed, e.smart->scan_arc_deg, e.smart->rest_rot.y);
                    e.use_quat_rotation = false;
                    sync_group_transform(e);
                    const bh::TurretDetect d = bh::turret_detect(ts, dt, wc, e.forward_dir(), player_eye, e.smart->scan_range);
                    if (d.alarm && e.smart->graph_driven) {
                        raise_actor_event(static_cast<int>(i), gameplay::actor::ActorEvent::OnSpotted, {}, e.smart->scan_range);
                    } else if (d.alarm) {
                        play_spatial_ping(wc, 1.55f);
                        // Wireless Radio Alarm: alert all Smart AI Guards within 38m + fire linked signal!
                        (void)ai_alert_near(wc, player_feet, 38.0f);
                        if (e.smart->link_target_guid != 0u) {
                            pending_signals.push_back(static_cast<int>(i));
                        }
                    }
                } else {
                    bh::turret_disable(ts);
                }
                e.smart->scan_phase = ts.phase;
                e.smart->alert_cooldown = ts.alarm_cooldown;
                e.smart->alert_active = ts.alert_active;
            }

            // 4) Uncharted-Style Cover Vault Hop (Space near waist-high vaultable cover while moving toward it)
            if (e.smart->vaultable && bh::try_vault(key_space_pressed, dist, wc - player_feet, player_fwd, io_player_vel)) {
                play_spatial_ping(wc, 0.78f);
            }
        }

        // Dispatch any TriggerZone / Turret wireless Event Wiring signals safely outside the loop
        for (int sidx : pending_signals) {
            dispatch_smart_signal(sidx, player_feet, world);
        }

        // Handle [E] Interaction Trigger on the nearest Smart Actor
        if (key_e_pressed && smart_nearest_interact_idx_ >= 0 &&
            smart_nearest_interact_idx_ < static_cast<int>(entities.size())) {
            const int iidx = smart_nearest_interact_idx_;
            auto& target = entities[static_cast<usize>(iidx)];
            if (target.smart->graph_driven) {
                raise_actor_event(iidx, gameplay::actor::ActorEvent::OnInteract); // the graph decides
            } else if (target.smart->role == SmartActorRole::InteractiveDoor) {
                if (target.smart->locked_actor) {
                    play_spatial_ping(target.world_center(), 0.55f);
                    toast("Door is Locked — use a linked Keypad Switch!");
                } else {
                    target.smart->is_open = !target.smart->is_open;
                    play_spatial_ping(target.world_center(), target.smart->is_open ? 1.18f : 0.84f);
                }
            } else if (target.smart->role == SmartActorRole::KeypadSwitch) {
                play_spatial_ping(target.world_center(), 1.38f);
                if (target.smart->link_target_guid != 0u || target.smart->link_action == SmartLinkAction::AlertAI) {
                    dispatch_smart_signal(iidx, player_feet, world);
                } else {
                    toast("Keypad activated (link a Target in Inspector -> Event Wiring)");
                }
            } else if (target.smart->role == SmartActorRole::SecurityTurret) {
                target.smart->locked_actor = !target.smart->locked_actor;
                target.smart->alert_active = false;
                play_spatial_ping(target.world_center(), 1.32f);
                toast(target.smart->locked_actor ? "Security Turret Hacked (Disabled)" : "Security Turret Re-Enabled");
            } else if (target.smart->role == SmartActorRole::ElevatorPlatform) {
                target.smart->is_open = !target.smart->is_open;
                play_spatial_ping(target.world_center(), target.smart->is_open ? 1.15f : 0.85f);
            } else {
                target.smart->is_open = !target.smart->is_open;
                play_spatial_ping(target.world_center(), 1.05f);
                if (target.smart->link_target_guid != 0u) dispatch_smart_signal(iidx, player_feet, world);
                else toast("Interacted: " + target.name);
            }
            fire_smart_actor_lua_event(target, "on_interact", {}, 0.0f, player_feet);
        }
        pump_wiring_bus(dt, player_feet, world);
    }

    // ---- 3D DRAG & DROP GHOST PREVIEW + TACTICAL EDITOR GIZMOS + PLAY MODE [E] HUD ----
    template <typename ProjectFn, typename RayFn>
    void draw_smart_actor_viewport_overlays(renderer::UiOverlay& ui, const platform::Input& input,
                                            f32 m_x, f32 m_y, f32 m_w, f32 m_h, f32 mx, f32 my, f32 sc,
                                            const ProjectFn& project_3d, const RayFn& raycast_ground_fn) {
        auto in_vp = [&](const Vec2& p) {
            return p.x >= m_x && p.x <= m_x + m_w && p.y >= m_y && p.y <= m_y + m_h;
        };

        // 1) Live 3D Ghost Preview while dragging ANY .nova.prefab.json from Content Browser!
        if (editor_mode && cb_drag_.active() && cb_drag_started_ &&
            cb_drag_.kind == renderer::UiDragKind::AssetFile && !over_content_browser_ &&
            mx >= m_x && mx <= m_x + m_w && my >= m_y && my <= m_y + m_h) {
            if (nova::editor::classify_asset_path(cb_drag_.path, false) == nova::editor::AssetType::Prefab) {
                if (std::abs(input.wheel_delta()) > 0.01f) {
                    smart_drag_yaw_deg_ += (input.wheel_delta() > 0.0f ? 15.0f : -15.0f);
                }
                const Vec3 drop_pt = raycast_ground_fn(mx, my);
                const f32 yr = math::radians(smart_drag_yaw_deg_);
                const Vec3 ax_r{std::cos(yr), 0.0f, -std::sin(yr)};
                const Vec3 ax_f{std::sin(yr), 0.0f,  std::cos(yr)};
                const Vec3 ax_u{0.0f, 1.0f, 0.0f};
                const Vec4 col_ghost{0.18f, 0.94f, 0.72f, 0.95f};
                const Vec4 col_ring{0.24f, 0.90f, 1.00f, 0.80f};

                // Ground landing ring
                constexpr int kSeg = 28;
                Vec2 prev{}; bool prev_ok = false;
                for (int s = 0; s <= kSeg; ++s) {
                    const f32 a = (static_cast<f32>(s) / kSeg) * 2.0f * math::kPi;
                    const Vec3 wp = drop_pt + Vec3{std::cos(a) * 0.72f, 0.03f, std::sin(a) * 0.72f};
                    Vec2 pt{};
                    if (project_3d(wp, pt)) {
                        if (prev_ok) ui.line(prev.x, prev.y, pt.x, pt.y, 2.0f * sc, col_ring);
                        prev = pt; prev_ok = true;
                    } else prev_ok = false;
                }
                // 3D Ghost bounding box (1.0 x 1.2 x 1.0m) + forward direction arrow
                const Vec3 c = drop_pt + Vec3{0.0f, 0.6f, 0.0f};
                const Vec3 hx = ax_r * 0.55f, hy = ax_u * 0.60f, hz = ax_f * 0.55f;
                Vec3 corners[8] = {
                    c - hx - hy - hz, c + hx - hy - hz, c + hx - hy + hz, c - hx - hy + hz,
                    c - hx + hy - hz, c + hx + hy - hz, c + hx + hy + hz, c - hx + hy + hz
                };
                Vec2 cp[8]; bool ok[8];
                for (int k = 0; k < 8; ++k) ok[k] = project_3d(corners[k], cp[k]);
                static constexpr int edges[12][2] = {
                    {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
                };
                for (const auto& ed : edges) {
                    if (ok[ed[0]] && ok[ed[1]]) {
                        ui.line(cp[ed[0]].x, cp[ed[0]].y, cp[ed[1]].x, cp[ed[1]].y, 1.9f * sc, col_ghost);
                    }
                }
                Vec2 p0{}, p1{};
                if (project_3d(drop_pt + Vec3{0, 0.15f, 0}, p0) && project_3d(drop_pt + Vec3{0, 0.15f, 0} + ax_f * 1.1f, p1)) {
                    ui.line(p0.x, p0.y, p1.x, p1.y, 2.6f * sc, Vec4{1.0f, 0.84f, 0.24f, 0.98f});
                }
                if (project_3d(drop_pt + Vec3{0, 1.38f, 0}, p0) && in_vp(p0)) {
                    const std::string lbl = std::format("Drop Smart Actor: {}  (Wheel: {:.0f} deg)",
                                                        cb_drag_.path.stem().string(), smart_drag_yaw_deg_);
                    const f32 tw = ui.measure_text(lbl, 11.5f * sc) + 18.0f * sc;
                    ui.rect_rounded(p0.x - tw * 0.5f, p0.y - 12.0f * sc, tw, 22.0f * sc, 6.0f * sc,
                                    renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.92f), col_ghost, 1.2f * sc);
                    ui.text(p0.x - tw * 0.5f + 9.0f * sc, p0.y - 7.5f * sc, lbl, 11.5f * sc, renderer::kNovaStudioTheme.text);
                }
            }
        }

        // 2) Editor Mode Tactical Smart Object Markup Gizmos (selected Smart Actor)
        if (editor_mode && selected >= 0 && selected < static_cast<int>(entities.size())) {
            const auto& e = entities[static_cast<usize>(selected)];
            if (e.visible && e.smart->enabled && !e.smart->destroyed) {
                const Vec3 wc = e.world_center();
                auto draw_ground_ring = [&](const Vec3& ctr, f32 rad, const Vec4& col) {
                    constexpr int kS = 36;
                    Vec2 prev{}; bool pok = false;
                    for (int s = 0; s <= kS; ++s) {
                        const f32 a = (static_cast<f32>(s) / kS) * 2.0f * math::kPi;
                        Vec2 pt{};
                        if (project_3d({ctr.x + std::cos(a) * rad, e.position.y + 0.04f, ctr.z + std::sin(a) * rad}, pt)) {
                            if (pok) ui.line(prev.x, prev.y, pt.x, pt.y, 1.8f * sc, col);
                            prev = pt; pok = true;
                        } else pok = false;
                    }
                };
                if (e.smart->explosive) {
                    draw_ground_ring(wc, e.smart->blast_radius, Vec4{1.0f, 0.48f, 0.14f, 0.78f});
                }
                if (e.smart->interactable || e.smart->auto_trigger) {
                    draw_ground_ring(wc, e.smart->trigger_radius, Vec4{0.20f, 0.88f, 1.0f, 0.75f});
                }
                if (e.smart->ai_cover_slot) {
                    const Vec3 fwd = e.forward_dir();
                    const f32 off = std::max(0.65f, e.half_extents.z * std::abs(e.scale.z) + 0.55f);
                    for (f32 sgn : {-1.0f, 1.0f}) {
                        Vec2 sp{};
                        const Vec3 cp{wc.x + fwd.x * off * sgn, e.position.y + 0.35f, wc.z + fwd.z * off * sgn};
                        if (project_3d(cp, sp) && in_vp(sp)) {
                            ui.circle_filled(sp.x, sp.y, 6.0f * sc, Vec4{0.16f, 0.92f, 0.56f, 0.92f}, 14);
                            ui.text(sp.x + 9.0f * sc, sp.y - 6.0f * sc, "AI COVER", 10.0f * sc, Vec4{0.28f, 1.0f, 0.68f, 0.95f});
                        }
                    }
                }
                if (e.smart->vaultable) {
                    const Vec3 rgt = e.right_dir();
                    const f32 hx = e.half_extents.x * std::abs(e.scale.x);
                    const f32 top_y = wc.y + e.half_extents.y * std::abs(e.scale.y) + 0.04f;
                    Vec2 va{}, vb{};
                    if (project_3d({wc.x - rgt.x * hx, top_y, wc.z - rgt.z * hx}, va) &&
                        project_3d({wc.x + rgt.x * hx, top_y, wc.z + rgt.z * hx}, vb)) {
                        ui.line(va.x, va.y, vb.x, vb.y, 3.0f * sc, Vec4{0.22f, 0.92f, 1.0f, 0.95f});
                    }
                }
                if (e.smart->role == SmartActorRole::SecurityTurret) {
                    const Vec3 fwd = e.forward_dir();
                    const Vec3 rgt = e.right_dir();
                    const f32 half_rad = math::radians(e.smart->scan_arc_deg * 0.5f);
                    const Vec3 dL = fwd * std::cos(half_rad) - rgt * std::sin(half_rad);
                    const Vec3 dR = fwd * std::cos(half_rad) + rgt * std::sin(half_rad);
                    Vec2 o2{}, l2{}, r2{};
                    if (project_3d(wc, o2) && project_3d(wc + dL * e.smart->scan_range, l2) &&
                        project_3d(wc + dR * e.smart->scan_range, r2)) {
                        const Vec4 cc{1.0f, 0.28f, 0.24f, 0.80f};
                        ui.line(o2.x, o2.y, l2.x, l2.y, 1.8f * sc, cc);
                        ui.line(o2.x, o2.y, r2.x, r2.y, 1.8f * sc, cc);
                        ui.line(l2.x, l2.y, r2.x, r2.y, 1.4f * sc, Vec4{1.0f, 0.28f, 0.24f, 0.45f});
                    }
                }
            }
        }

        // 2b) Editor Mode Curved 3D Event Wiring Lines (Sender -> Target, Unreal/Frostbite style!)
        if (editor_mode) {
            if (smart_link_picking_active_) {
                const std::string pmsg = "EVENT WIRING: Click any object in the 3D Viewport to link Target  (Esc to cancel)";
                const f32 pw = ui.measure_text(pmsg, 12.0f * sc) + 28.0f * sc;
                const f32 px = m_x + (m_w - pw) * 0.5f;
                const f32 py = m_y + 16.0f * sc;
                ui.rect_rounded(px, py, pw, 28.0f * sc, 7.0f * sc,
                                Vec4{0.04f, 0.14f, 0.12f, 0.94f}, Vec4{0.20f, 0.96f, 0.74f, 1.0f}, 1.5f * sc);
                ui.text(px + 14.0f * sc, py + 7.5f * sc, pmsg, 12.0f * sc, renderer::kNovaStudioTheme.text);
            }
            for (usize si = 0; si < entities.size(); ++si) {
                const auto& snd = entities[si];
                if (!snd.visible || !snd.smart->enabled) continue;
                const u64 tguids[2] = {snd.smart->link_target_guid, snd.smart->link_target_guid_2};
                for (int slot = 0; slot < 2; ++slot) {
                    if (tguids[slot] == 0u) continue;
                    const int tidx = find_entity_by_guid(tguids[slot]);
                    if (tidx < 0 || tidx >= static_cast<int>(entities.size())) continue;
                    const auto& tgt = entities[static_cast<usize>(tidx)];
                    const bool hi = (static_cast<int>(si) == selected || tidx == selected);
                    const Vec3 pA = snd.world_center() + Vec3{0.0f, 0.25f + static_cast<f32>(slot) * 0.14f, 0.0f};
                    const Vec3 pB = tgt.world_center() + Vec3{0.0f, 0.25f, 0.0f};
                    const f32 lift = std::clamp(math::length(pB - pA) * (slot == 0 ? 0.28f : 0.36f), 0.65f, 5.2f);
                    const Vec3 pMid = (pA + pB) * 0.5f + Vec3{0.0f, lift, 0.0f};
                    const Vec4 wire_col = (slot == 0)
                        ? (hi ? Vec4{0.22f, 0.96f, 0.76f, 0.96f} : Vec4{0.20f, 0.78f, 0.96f, 0.42f})
                        : (hi ? Vec4{1.00f, 0.78f, 0.24f, 0.96f} : Vec4{0.96f, 0.68f, 0.22f, 0.42f});
                    constexpr int kCurve = 20;
                    Vec2 prev{}; bool pok = false;
                    for (int k = 0; k <= kCurve; ++k) {
                        const f32 t = static_cast<f32>(k) / kCurve;
                        const f32 it = 1.0f - t;
                        const Vec3 wp = pA * (it * it) + pMid * (2.0f * it * t) + pB * (t * t);
                        Vec2 pt{};
                        if (project_3d(wp, pt)) {
                            if (pok) ui.line(prev.x, prev.y, pt.x, pt.y, (hi ? 2.6f : 1.5f) * sc, wire_col);
                            prev = pt; pok = true;
                        } else pok = false;
                    }
                    const f32 pt_t = std::fmod(ui_time_sec_ * 0.65f + static_cast<f32>(slot) * 0.35f, 1.0f);
                    const f32 ipt = 1.0f - pt_t;
                    const Vec3 pulse_w = pA * (ipt * ipt) + pMid * (2.0f * ipt * pt_t) + pB * (pt_t * pt_t);
                    Vec2 pulse_2d{};
                    if (project_3d(pulse_w, pulse_2d) && in_vp(pulse_2d)) {
                        ui.circle_filled(pulse_2d.x, pulse_2d.y, (hi ? 5.0f : 3.2f) * sc, Vec4{1.0f, 0.90f, 0.28f, 0.96f}, 12);
                    }
                    if (hi) {
                        Vec2 mid2{};
                        if (project_3d(pMid, mid2) && in_vp(mid2)) {
                            const std::string lbl = (snd.smart->signal_delay_sec > 0.05f)
                                ? std::format("#{} {} ({:.1f}s)", slot + 1, smart_link_action_label(snd.smart->link_action), snd.smart->signal_delay_sec)
                                : std::format("#{} {}", slot + 1, smart_link_action_label(snd.smart->link_action));
                            const f32 lw = ui.measure_text(lbl, 10.5f * sc) + 14.0f * sc;
                            ui.rect_rounded(mid2.x - lw * 0.5f, mid2.y - 10.0f * sc, lw, 19.0f * sc, 5.0f * sc,
                                            renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.92f), wire_col, 1.0f * sc);
                            ui.text(mid2.x - lw * 0.5f + 7.0f * sc, mid2.y - 6.5f * sc, lbl, 10.5f * sc, renderer::kNovaStudioTheme.text);
                        }
                    }
                }
            }
        }

        // 3) Play Mode Floating Uncharted/GTA [E] Interact Prompt + Wounded HP Bars + Turret Alert!
        if (!editor_mode) {
            const auto widget_shown = [&](const CraftEntity& e, gameplay::actor::ActorWidget w, bool builtin) {
                const gameplay::actor::ActorWidgetState* ws = actor_widget_state(e);
                return ws ? ws->is_shown(w) : builtin;
            };
            if (smart_nearest_interact_idx_ >= 0 && smart_nearest_interact_idx_ < static_cast<int>(entities.size()) &&
                widget_shown(entities[static_cast<usize>(smart_nearest_interact_idx_)], gameplay::actor::ActorWidget::Prompt, true)) {
                const auto& e = entities[static_cast<usize>(smart_nearest_interact_idx_)];
                Vec2 p{};
                const Vec3 anchor = e.world_center() + Vec3{0.0f, e.half_extents.y * std::abs(e.scale.y) * 0.45f + 0.25f, 0.0f};
                if (project_3d(anchor, p) && in_vp(p)) {
                    std::string act_lbl = e.smart->interact_prompt;
                    if (e.smart->role == SmartActorRole::InteractiveDoor) {
                        act_lbl = e.smart->locked_actor ? "Locked" : (e.smart->is_open ? "Close Door" : "Open Door");
                    } else if (e.smart->role == SmartActorRole::SecurityTurret) {
                        act_lbl = e.smart->locked_actor ? "Re-Enable Turret" : "Hack Turret";
                    }
                    const std::string txt = "  " + act_lbl;
                    const f32 kw = 24.0f * sc;
                    const f32 tw = kw + ui.measure_text(txt, 12.5f * sc) + 18.0f * sc;
                    const f32 th = 28.0f * sc;
                    const f32 bx = p.x - tw * 0.5f;
                    const f32 by = p.y - th * 0.5f;
                    const Vec4 accent = e.smart->locked_actor ? Vec4{0.96f, 0.34f, 0.30f, 1.0f} : Vec4{0.20f, 0.94f, 0.72f, 1.0f};
                    ui.rect_rounded(bx, by, tw, th, 8.0f * sc, renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.90f), accent, 1.4f * sc);
                    ui.rect_rounded(bx + 5.0f * sc, by + 4.0f * sc, kw, th - 8.0f * sc, 5.0f * sc, accent);
                    ui.text(bx + 12.0f * sc, by + 6.5f * sc, "E", 12.5f * sc, renderer::kNovaStudioTheme.chrome);
                    ui.text(bx + 5.0f * sc + kw + 4.0f * sc, by + 7.0f * sc, act_lbl, 12.5f * sc, renderer::kNovaStudioTheme.text);
                }
            }
            for (const auto& e : entities) {
                if (!e.visible || !e.smart->enabled || e.smart->destroyed) continue;
                // Damaged HP bar
                if (e.smart->destructible && e.smart->health < e.smart->max_health && e.smart->max_health > 1.0f &&
                    widget_shown(e, gameplay::actor::ActorWidget::HealthBar, true)) {
                    Vec2 p{};
                    const Vec3 top = e.world_center() + Vec3{0.0f, e.half_extents.y * std::abs(e.scale.y) + 0.25f, 0.0f};
                    if (project_3d(top, p) && in_vp(p)) {
                        const f32 bw = 64.0f * sc, bh = 6.0f * sc;
                        const f32 frac = std::clamp(e.smart->health / e.smart->max_health, 0.0f, 1.0f);
                        ui.rect_rounded(p.x - bw * 0.5f, p.y, bw, bh, 3.0f * sc, renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.85f));
                        ui.rect_rounded(p.x - bw * 0.5f, p.y, bw * frac, bh, 3.0f * sc,
                                        frac < 0.35f ? Vec4{1.0f, 0.24f, 0.18f, 0.95f} : Vec4{1.0f, 0.72f, 0.18f, 0.95f});
                    }
                }
                // Armed Delay Countdown Badge (e.g. "1.4s" bomb/door timer!)
                if (e.smart->delay_armed && e.smart->pending_delay_t > 0.0f) {
                    Vec2 p{};
                    const Vec3 top = e.world_center() + Vec3{0.0f, e.half_extents.y * std::abs(e.scale.y) + 0.45f, 0.0f};
                    if (project_3d(top, p) && in_vp(p)) {
                        const std::string ctxt = std::format("SIGNAL {:.1f}s", e.smart->pending_delay_t);
                        const f32 pw = ui.measure_text(ctxt, 11.5f * sc) + 18.0f * sc;
                        const f32 ph = 22.0f * sc;
                        ui.rect_rounded(p.x - pw * 0.5f, p.y - ph, pw, ph, 6.0f * sc,
                                        Vec4{0.34f, 0.18f, 0.03f, 0.92f}, Vec4{1.0f, 0.76f, 0.20f, 1.0f}, 1.3f * sc);
                        ui.text(p.x - pw * 0.5f + 9.0f * sc, p.y - ph + 4.5f * sc, ctxt, 11.5f * sc, Vec4{1.0f, 0.96f, 0.84f, 1.0f});
                    }
                }
                // World label (UI Widget label / SetUiText)
                if (const gameplay::actor::ActorWidgetState* ws = actor_widget_state(e);
                    ws && ws->is_shown(gameplay::actor::ActorWidget::Label) && !ws->label.empty()) {
                    Vec2 p{};
                    const Vec3 top = e.world_center() + Vec3{0.0f, e.half_extents.y * std::abs(e.scale.y) + 0.75f, 0.0f};
                    if (project_3d(top, p) && in_vp(p)) {
                        const f32 fs = 12.0f * sc;
                        const f32 pw = ui.measure_text(ws->label, fs) + 18.0f * sc;
                        const f32 ph = 22.0f * sc;
                        ui.rect_rounded(p.x - pw * 0.5f, p.y - ph, pw, ph, 6.0f * sc,
                                        renderer::ui_alpha(renderer::kNovaStudioTheme.panel, 0.88f), Vec4{0.76f, 0.48f, 1.0f, 1.0f}, 1.2f * sc);
                        ui.text(p.x - pw * 0.5f + 9.0f * sc, p.y - ph + 4.5f * sc, ws->label, fs, renderer::kNovaStudioTheme.text);
                    }
                }
                // Alert Badge (turrets; any actor whose UI Widget shows it, while alerted)
                if (e.smart->alert_active &&
                    widget_shown(e, gameplay::actor::ActorWidget::AlertBadge, e.smart->role == SmartActorRole::SecurityTurret)) {
                    Vec2 p{};
                    const Vec3 top = e.world_center() + Vec3{0.0f, 0.75f, 0.0f};
                    if (project_3d(top, p) && in_vp(p)) {
                        const f32 pw = 86.0f * sc, ph = 22.0f * sc;
                        ui.rect_rounded(p.x - pw * 0.5f, p.y - ph, pw, ph, 6.0f * sc,
                                        Vec4{0.55f, 0.06f, 0.06f, 0.92f}, Vec4{1.0f, 0.32f, 0.24f, 1.0f}, 1.3f * sc);
                        ui.text(p.x - pw * 0.5f + 10.0f * sc, p.y - ph + 4.5f * sc, "! DETECTED", 11.5f * sc, renderer::kNovaStudioTheme.text);
                    }
                }
            }
        }
    }
