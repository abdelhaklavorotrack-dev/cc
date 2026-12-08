class Studio {
public:
    enum class ProjectAction : u8 { None, ExitApp, Home, OpenProject, OpenRecent, NewEmpty, NewVillage, OpenClayGi, OpenEmptyLevel, OpenPitchBlackEmptyLevel, OpenLimestoneFloor, OpenShaderBenchmark, OpenFractureArena, OpenTechShowcaseDemo, OpenRoseDeMaiShowcase, ImportLegacy };

    ~Studio() {
        cancel_async_import();
        log_buf_.detach();
        asset_vfs_.shutdown();
    }

    void shutdown_gpu_resources(rhi::Device& dev) {
        thumb_cache_.destroy_all_gpu(dev);
    }

    [[nodiscard]] bool wants_keyboard() const noexcept {
        return focused_text_id != 0 || cmd_palette_.is_open() || gamepad_listen_ >= 0;
    }

    // ---- Phase F.3: gamepad mapping (Pawn Studio > Controls), saved to nova_gamepad.cfg in the working folder ----
    platform::PadMapping gamepad_map_ = platform::PadMapping::defaults();
    int gamepad_listen_ = -1; // pad button waiting for a key / mouse press in the Controls tab
    f32 gamepad_listen_t_ = 0.0f; // ui_time_sec_ when listening started (the click that started it is not a bind)
    bool gamepad_map_dirty_ = false; // a slider moved: saved when it is released
    bool gamepad_map_loaded_ = false;
    static constexpr const char* kGamepadMapFile = "nova_gamepad.cfg";

    [[nodiscard]] bool gamepad_listening() const noexcept { return gamepad_listen_ >= 0; }
    // A row left listening when the Controls tab is closed would keep the keyboard captured.
    void drop_hidden_gamepad_listen() noexcept {
        if (gamepad_listen_ >= 0 && (!win_pawn_studio_.open || pawn_ui_.active_tab != 5)) gamepad_listen_ = -1;
    }

    void ensure_gamepad_mapping_loaded() {
        if (gamepad_map_loaded_) return;
        gamepad_map_loaded_ = true;
        std::ifstream f(kGamepadMapFile, std::ios::binary);
        if (!f) return; // first run: defaults
        std::ostringstream ss;
        ss << f.rdbuf();
        platform::pad_mapping_from_text(ss.str(), gamepad_map_);
    }

    bool save_gamepad_mapping() {
        return core::write_file_atomic(kGamepadMapFile, platform::pad_mapping_to_text(gamepad_map_)).has_value();
    }

    bool raw_screenshot_req = false;
    bool raw_screenshot_deep16 = false;
    bool reference_compare_req = false; // real-time vs path-traced reference (HDR-FLIP + exposure bias report)
    bool open_screenshots_req = false;
    f32 shutter_flash_timer = 0.0f;
    // NOVA-CineStream Zero-Stall High-Detail Streaming Video Recorder [F4]:
    bool stream_rec_toggle_req = false;
    bool stream_rec_active = false;
    f64 stream_rec_elapsed = 0.0;
    f64 stream_rec_mb = 0.0;
    f64 stream_rec_ratio = 0.0;
    f64 stream_rec_mbps = 0.0;
    u32 stream_rec_coalesced_pct = 0;
    u32 stream_rec_w = 0, stream_rec_h = 0;

    enum class InspectorTab : u8 { Object = 0, Camera = 1, Lighting = 2, Render = 3, Physics = 4, Model = 5 };
    enum class MeshSelectMode : u8 { Vertex = 0, Edge = 1, Face = 2 };
    enum class MeshOpMode : u8 {
        None = 0,
        LoopCut = 1,
        ExtrudeDrag = 2,
        ScaleDrag = 3,
        GrabDrag = 4,
        RotateDrag = 5,
        InsetDrag = 6,
        BevelDrag = 7,
        ExtrudeMenu = 8,
    };
    struct MeshEditState {
        bool active = false;
        bool isolate_view = false;
        MeshSelectMode select_mode = MeshSelectMode::Face;
        MeshOpMode op_mode = MeshOpMode::None;

        std::vector<u32> sel_verts;
        std::vector<renderer::PolyEdge> sel_edges;
        std::vector<u32> sel_faces;

        f32 extrude_dist = 0.50f;
        f32 inset_thickness = 0.18f;
        f32 inset_depth = 0.0f;
        f32 bevel_width = 0.08f;
        u32 bevel_segments = 2;
        u32 subdivide_cuts = 1;
        u32 loop_cut_count = 1;
        f32 loop_cut_slide = 0.50f;
        renderer::PolyEdge hovered_loop_edge{};

        // ---- Smart Retopology / Remesh ----
        f32 retopo_voxel = 0.0f;          // 0 = automatic quad size
        f32 retopo_adaptivity = 0.45f;    // 0 = uniform quads, 1 = dissolve flat areas
        u32 retopo_target = 0;            // 0 = driven by quad size
        bool retopo_preserve_sharp = true;
        bool retopo_symmetry = false;
        bool req_retopo = false;
        renderer::RetopoStats last_retopo_stats{};

        // Live Blender-style Modal Engine state (G, R, S, E, Alt+E, I, Ctrl+B, Shift+D)
        bool req_modal_extrude = false;
        bool req_modal_extrude_normals = false;
        bool req_modal_extrude_individual = false;
        bool req_modal_scale = false;
        bool req_modal_grab = false;
        bool req_modal_rotate = false;
        bool req_modal_inset = false;
        bool req_modal_bevel = false;
        bool req_modal_duplicate = false;
        bool modal_per_vert_normal = false;
        Vec2 extrude_menu_pos{0.0f, 0.0f};
        Vec2 modal_start_mouse{0.0f, 0.0f};
        Vec2 modal_pivot_px{0.0f, 0.0f};
        Vec3 modal_pivot_local{0.0f, 0.0f, 0.0f};
        Vec3 modal_axis_local{0.0f, 1.0f, 0.0f};
        Vec2 modal_screen_dir{0.0f, -1.0f};
        f32 modal_px_per_unit = 120.0f;
        f32 modal_start_radius = 60.0f;
        f32 modal_start_angle = 0.0f;
        f32 modal_value = 0.0f;
        f32 modal_aux_value = 0.0f;
        int modal_axis_lock = -1; // -1=free/XYZ, 0=X, 1=Y, 2=Z
        int modal_prev_lock = -2;
        u32 modal_prev_segs = 0;
        std::vector<u32> modal_verts;
        std::vector<Vec3> modal_base_verts;
        std::vector<Vec3> modal_vert_normals;
        std::vector<renderer::PolyEdge> modal_bevel_edges;
        std::vector<u32> modal_inset_faces;
        renderer::PolyMesh modal_cancel_snapshot{};

        int active_gizmo_axis = -1;
        Vec2 gizmo_start_mouse{0.0f, 0.0f};
        std::vector<Vec3> gizmo_start_verts;
        Vec3 gizmo_start_pivot{0.0f, 0.0f, 0.0f};
        Vec3 gizmo_start_world_center{0.0f, 0.0f, 0.0f};
        f32 gizmo_start_axis_t = 0.0f;
        bool gizmo_use_ray_axis = true;
        Vec2 gizmo_start_axis_dir{1.0f, 0.0f};
        f32 gizmo_start_world_per_px = 0.01f;

        std::vector<renderer::PolyMesh> undo_stack;
        std::vector<renderer::PolyMesh> redo_stack;

        void clear_selection() {
            sel_verts.clear();
            sel_edges.clear();
            sel_faces.clear();
            active_gizmo_axis = -1;
        }
    };
    enum class ViewportLayout : u8 { Single = 0, Split2 = 1, Quad4 = 2, DualCam = 3 };
    enum class OrthoAxis : u8 { Top = 0, Front = 1, Right = 2 };
    struct OrthoPaneState {
        OrthoAxis axis = OrthoAxis::Top;
        Vec2 pan{0.0f, 0.0f};
        f32 zoom = 22.0f; // pixels per metre
    };

    bool editor_mode = true;
    bool play_fullscreen = false;      // false = Play in Viewport (PIE, default); true = Play Fullscreen
    bool play_debug_hotkeys = false;   // opt-in sandbox debug keys in Play Mode (N=AI, J=Ragdoll, H=Hit)
    bool standalone_game_mode = false; // true when launched as an exported standalone game (zero Editor UI!)
    bool standalone_quit_requested = false; // exported game: "Stop Play" means quit, there is no editor to return to
    std::string standalone_game_title{};
    bool play_mouse_captured = false;  // in PIE mode: click Game viewport to capture FPS mouse, ESC releases!
    ViewportLayout pre_play_layout_ = ViewportLayout::Single;
    bool ui_visible = true;
    bool left_panel_open = true;
    bool right_panel_open = true;
    bool content_browser_open = true;
    bool viewport_maximized = false;
    f32 dock_left_w = 276.0f;    // live resizable via Left Splitter (180..480)
    f32 dock_right_w = 368.0f;   // live resizable via Right Splitter (260..620)
    f32 dock_bottom_h = 248.0f;  // live resizable via Bottom Splitter (120..520)
    int active_dock_splitter = 0; // 0=None, 1=Left, 2=Right, 3=Bottom, 4=CenterSplit, 5=DualCam, 6=QuadV, 7=QuadH, 8=QuadCenter2D, 9=CornerBL, 10=CornerBR
    platform::CursorShape desired_cursor = platform::CursorShape::Arrow;
    u32 active_rail_tab = 0; // 0=Scene, 1=Assets, 2=Materials, 3=Model, 4=Camera, 5=Physics, 6=Settings
    u32 focused_text_id = 0;
    bool show_collider_debug = false;
    bool show_light_debug = false;
    bool show_audio_debug = false;
    bool show_camera_debug = true;
    bool show_editor_cam_in_ortho = false; // clean 2D ortho views without giant purple editor-cam cone by default!
    bool show_axis_gizmo = true;
    bool show_selection_box = true;
    bool show_gpu_profiler = false;   // F3 GPU profiler starts closed; press F3 anytime to inspect passes
    // Live hardware telemetry fed by main loop (real CPU %, RAM GB, GPU %/ms, Vulkan VRAM GB, real FPS)
    f32 live_fps = 0.0f;
    f32 live_cpu_pct = 0.0f;
    f32 live_ram_used_gb = 0.0f;
    f32 live_ram_total_gb = 0.0f;
    f32 live_gpu_pct = 0.0f;
    f32 live_vram_used_gb = 0.0f;
    f32 live_vram_total_gb = 0.0f;
    bool show_output_log = false;
    bool surface_snap_enabled = true;      // AAA Level-Design Non-Penetrating Surface Contact Lock!
    f32 surface_snap_magnet = 0.14f;       // Magnetic flush snap distance (meters)
    f32 snap_step = 0.25f; // Move grid snap in metres (Toolbar snap menu / Status Bar)
    // UE-style independent transform snaps (Move = snap_enabled + snap_step above)
    bool rot_snap_enabled = true;
    f32 rot_snap_deg = 15.0f;
    bool scale_snap_enabled = false;
    f32 scale_snap_step = 0.25f;

    // Phase 4: FrostEd World Environment & Wind Simulation + Workspaces!
    enum class WorkspacePreset : u8 { DefaultStudio = 0, LookDevLighting = 1, LevelDesignCad = 2, Modeling3D = 3, AudioFxSim = 4 };
    WorkspacePreset active_workspace = WorkspacePreset::DefaultStudio;
    struct WindEnvironmentConfig {
        f32 direction_deg = 42.6f;          // 0..360 deg world heading
        f32 strength = 18.0f;               // 0..100 (FrostEd scale; ~18 = gentle breeze, 50 = gale, 85 = storm)
        f32 variation_mult = 1.28f;         // macro gust amplitude multiplier
        f32 variation_rate = 2.32f;         // macro gust frequency multiplier
        f32 micro_variation = 0.085f;       // high-frequency flutter
        f32 turbulence_mult = 10.0f;        // spatial curl turbulence intensity
        f32 turbulence_scale = 0.50f;       // spatial turbulence frequency
        bool drive_cloth = true;            // live-feeds wind vector into Verlet ClothSimulation!
        bool drive_water = true;            // live-modulates AquaRT wave height & choppiness!
        bool show_wind_graph = true;        // FrostEd red/yellow live wind oscilloscope overlay!
        bool show_wind_field = false;       // 3D animated wind vector arrows across scene!
        bool show_force_bounds = false;     // 3D wind volume bounding cage
    };
    WindEnvironmentConfig wind_env{};
    ViewportLayout viewport_layout = ViewportLayout::Single;
    renderer::ViewportShading viewport_shading = renderer::ViewportShading::Lit;
    std::array<OrthoPaneState, 3> ortho_panes_{{
        {OrthoAxis::Top,   {0.0f, 0.0f}, 22.0f},
        {OrthoAxis::Front, {0.0f, 2.0f}, 24.0f},
        {OrthoAxis::Right, {0.0f, 2.0f}, 24.0f},
    }};
    Vec4 main_viewport_rect{0.0f, 0.0f, 0.0f, 0.0f};   // computed each frame for Single / Split2 / Quad4 / DualCam!
    Vec4 second_viewport_rect{0.0f, 0.0f, 0.0f, 0.0f}; // Right live 3D PBR pane in DualCam mode (Work + Preview!)
    // Blender-style Viewport Camera & Live Dual 3D Viewport controls
    bool ortho_view_active = false;       // [5 / Numpad 5] Perspective <-> Orthographic toggle
    std::string view_axis_label = "User"; // HUD badge: User / Front / Back / Right / Left / Top / Bottom / Camera
    f32 dual_split_ratio = 0.58f;         // Resizable vertical divider in DualCam mode (0.25..0.80)
    f32 quad_split_x = 0.50f;             // Resizable horizontal ratio in Split2 / Quad4 modes (0.20..0.80)
    f32 quad_split_y = 0.50f;             // Resizable vertical ratio in Quad4 mode (0.20..0.80)
    u8 second_vp_mode = 0u;               // 0=Camera Preview, 1=Free 3D View, 2=Front 3D, 3=Right 3D, 4=Top 3D
    // Independent per-pane shading modes (0=Scene Lit, 1=Lit+Wire, 2=Wireframe, 3=Clay, 4=LookDev)
    u8 left_vp_shading_mode = 0u;
    u8 second_vp_shading_mode = 0u;       // Default 0 = Real Scene Lit (Sky + Clouds + Sun + Shadows + PBR!)
    int dual_shading_menu_pane_ = -1;     // -1=closed, 0=Left pane popup, 1=Right pane popup
    f32 dual_shading_menu_x_ = 0.0f;
    f32 dual_shading_menu_y_ = 0.0f;
    bool dual_shading_menu_hit_ = false;
    void set_left_shading_mode(u8 m) noexcept {
        left_vp_shading_mode = static_cast<u8>(m % 5u);
        if (left_vp_shading_mode == 1u) viewport_shading = renderer::ViewportShading::WireframeOverlay;
        else if (left_vp_shading_mode == 2u) viewport_shading = renderer::ViewportShading::Wireframe;
        else viewport_shading = renderer::ViewportShading::Lit;
    }
    int preview_camera_entity = -1;       // Active CineCamera shown in the Right Preview Viewport
    Vec3 second_cam_pos{6.5f, 3.8f, 6.5f};
    f32 second_cam_yaw = math::radians(-135.0f);
    f32 second_cam_pitch = math::radians(-18.0f);
    f32 second_cam_fov_deg = 52.0f;
    bool second_vp_show_guides = true;    // Rule-of-thirds + film safe frame overlay in Camera Preview
    bool second_vp_swap_req = false;      // Swap Main Work View <-> Secondary Viewport camera
    bool align_cam_to_view_req = false;   // [Ctrl+Alt+0] Align active CineCamera to current Editor view
    bool toggle_cam_view_req = false;     // [0 / Numpad 0] Toggle active CineCamera view <-> Free Work view
    int blender_view_snap_req = 0;        // Queued view command: 1=Front,-1=Back,3=Right,-3=Left,7=Top,-7=Bot,2/4/6/8=Step,5=Ortho,9=Flip180
    Vec4 title_drag_rect{0.0f, 0.0f, 0.0f, 0.0f};      // {x0, y0, x1, h} native OS drag region on custom title bar
    InspectorTab inspector_tab = InspectorTab::Object;
    std::array<f32, 6> inspector_scroll_{};
    MeshEditState mesh_edit{};
    bool sec_mod_create_ = true;
    bool sec_mod_tools_ = true;
    bool sec_mod_retopo_ = true;
    bool sec_mod_params_ = true;
    bool sec_mod_shading_ = true;
    bool sec_cam_lenses_ = true;
    bool sec_cam_optics_ = true;
    bool sec_cam_fx_ = false;
    bool sec_cam_frame_ = true;
    bool sec_cam_rig_ = true;
    bool sec_sky_hdri_ = true;
    bool sec_sky_presets_ = true;
    bool sec_sky_sun_ = true;
    bool sec_sky_colors_ = false;
    bool sec_sky_atmo_ = true;
    bool sec_sky_post_ = true;
    bool sec_sky_clouds_ = true;
    int  color_look_id_ = 0; // 0=NOVA, 1=Daylight, 2=Kodak 2383, 3=Neutral, -1=Custom
    bool sec_rnd_rt_ = true;      // Render Mode
    bool sec_rnd_quality_ = true; // Lighting Quality (per mode)
    bool sec_rnd_debug_ = false;  // Debug Views
    bool sec_rnd_aa_ = true;      // Anti-Aliasing & Upscaling
    bool sec_rnd_dlss_ = true;    // (kept for saved layouts)
    bool sec_rnd_view_ = false;   // Viewport Display
    bool sec_sim_water_ = true;
    bool sec_sim_spawn_ = true;
    bool blank_scene = false; // true = New Scene (user builds from scratch with Sky, Light, Plane, Terrain!)
    bool clay_scene = false;  // true = Architectural Clay GI Lighting Benchmark Courtyard!
    bool inspect_sky = false;    // kept in sync with inspector_tab == Lighting
    bool inspect_camera = false; // kept in sync with inspector_tab == Camera
    renderer::CameraRig camera_rig{};
    int piloted_camera_entity = -1; // >= 0 when piloting a placed EntityKind::CineCamera actor (Unreal Pilot mode!)
    bool play_spawn_from_pawn_req = false;
    int cam_slot_save_req = -1;
    int cam_slot_recall_req = -1;
    bool cam_slot_instant_req = false;
    bool camera_reset_requested = false;
    Vec3 requested_cam_pos{0.0f, 4.2f, 13.5f};
    f32 requested_cam_yaw = math::radians(-90.0f);
    f32 requested_cam_pitch = math::radians(-11.0f);
    // Smooth Cubic Ease-Out Camera Glide (Double-Click or [F] Focus!)
    bool camera_glide_start_req = false;
    bool camera_glide_active = false;
    Vec3 glide_start_pos{0.0f, 0.0f, 0.0f};
    Vec3 glide_target_pos{0.0f, 0.0f, 0.0f};
    f32 glide_start_yaw = 0.0f;
    f32 glide_target_yaw = 0.0f;
    f32 glide_start_pitch = 0.0f;
    f32 glide_target_pitch = 0.0f;
    f32 glide_t = 0.0f;
    f32 glide_duration = 0.42f;
    GizmoMode gizmo_mode = GizmoMode::Move;
    LeftTab left_tab = LeftTab::Scene;
    OutlinerFilter outliner_filter = OutlinerFilter::All;
    ImportScaleMode import_scale_mode = ImportScaleMode::Smart;
    RenderControls render_controls;
    f32 editor_fly_speed = 9.0f; // adaptive fly speed (adjust with RMB + Scroll or slider in TASKS!)
    bool snap_enabled = false;
    SkyConfig sky;
    renderer::WaterSettings water_settings{0.28f, 12.0f, 0.82f, 25.0f, 0.68f,
                                           {0.012f, 0.060f, 0.095f}, {0.050f, 0.300f, 0.280f}};
    physics::ClothConfig cloth_cfg{};
    physics::ClothSimulation cloth_sim_{};
    std::vector<renderer::Vertex> cloth_verts_;
    u8 cloth_fabric_type_ = 0;   // 0=Silk, 1=Linen, 2=Velvet, 3=DenimTwill, 4=TechRipstop
    u8 cloth_color_idx_ = 0;     // 0=Pearl, 1=Azure, 2=Crimson, 3=Gold, 4=Graphite
    u32 cloth_grid_res_ = 44;    // 32 / 44 / 60
    f32 cloth_uv_tile_ = 5.0f;
    rhi::TextureHandle cloth_tex_alb_{};
    rhi::TextureHandle cloth_tex_nrm_{};
    rhi::TextureHandle cloth_tex_orm_{};
    rhi::TextureHandle cloth_tex_ao_{};
    f32 cloth_wind_yaw_deg_ = 32.0f;
    f32 cloth_wind_pitch_deg_ = 12.0f;
    bool cloth_scene_collisions_ = true;
    bool cloth_show_pins_ = true;
    bool cloth_sync_scene_wind_ = false;
    bool cloth_wind_pad_dragging_ = false;
    f32 cloth_ui_time_ = 0.0f;
    // Per-entity cloth state. The cloth_* members above always hold the ACTIVE cloth (the one the
    // inspector edits / that is being stepped); every other cloth entity parks its state here, keyed
    // by entity guid. bind_cloth() swaps state in and out (moves, never copies textures).
    struct ClothSlot {
        physics::ClothConfig cfg{};
        physics::ClothSimulation sim{};
        std::vector<renderer::Vertex> verts;
        u8 fabric = 0;
        u8 color = 0;
        u32 grid = 44;
        f32 uv_tile = 5.0f;
        rhi::TextureHandle alb{}, nrm{}, orm{}, ao{};
        f32 yaw = 32.0f;
        f32 pitch = 12.0f;
        bool sync_scene_wind = false;
    };
    std::unordered_map<u64, ClothSlot> cloth_slots_;
    u64 cloth_active_guid_ = 0;
    f32 cloth_step_ms_ = 0.0f; // CPU time of all cloth solves last frame
    u32 cloth_live_count_ = 0;
    // ---- Smart Contextual Building Tool (SGB Tool) State ----
    enum class SgbSubMode : u8 {
        DrawFootprint = 0,
        InsertWindow,
        InsertDoor,
        InsertLargeGlass,
        PlaceSconce,
        PlaceRailing,
        PlacePlant,
    };
    bool sgb_active_ = false;
    SgbSubMode sgb_mode_ = SgbSubMode::DrawFootprint;
    renderer::BuildingBlueprint sgb_bp_{};
    u64 sgb_guid_foundations_ = 0;
    u64 sgb_guid_walls_       = 0;
    u64 sgb_guid_roof_        = 0;
    u64 sgb_guid_inserts_     = 0;
    u64 sgb_guid_props_       = 0;
    std::vector<u64> sgb_light_guids_;
    renderer::MaterialId sgb_mat_wall_{};
    renderer::MaterialId sgb_mat_found_{};
    renderer::MaterialId sgb_mat_roof_{};
    renderer::MaterialId sgb_mat_frame_{};
    renderer::MaterialId sgb_mat_glass_{};
    renderer::MaterialId sgb_mat_wood_{};
    renderer::MaterialId sgb_mat_emissive_{};
    renderer::MaterialId sgb_mat_foliage_{};
    renderer::MaterialId sgb_mat_ceramic_{};
    u32 sgb_building_counter_ = 1u;
    std::vector<renderer::BuildingBlueprint> sgb_finalized_bps_;
    std::vector<renderer::BuildingBlueprint> sgb_undo_stack_;
    std::vector<renderer::BuildingBlueprint> sgb_redo_stack_;
    u8 sgb_cached_style_ = 255u;
    f32 sgb_insert_scale_ = 1.0f; // live scroll-wheel width multiplier (0.6x..2.0x)
    rhi::TextureHandle sgb_tex_wall_alb_{};
    rhi::TextureHandle sgb_tex_wall_nrm_{};
    rhi::TextureHandle sgb_tex_wall_orm_{};
    rhi::TextureHandle sgb_tex_wood_alb_{};
    rhi::TextureHandle sgb_tex_wood_nrm_{};
    rhi::TextureHandle sgb_tex_wood_orm_{};
    bool sgb_hover_ground_valid_ = false;
    Vec3 sgb_hover_ground_{};
    renderer::WallHitResult sgb_hover_wall_{};

    physics::PhysicsWorld rigid_world_{};
    const renderer::WorldRenderer* rigid_world_renderer_ = nullptr;
    bool physics_sim_in_editor_ = false;
    bool physics_world_dirty_ = true;
    bool physics_scale_dirty_pending_ = false;
    bool world_gravity_enabled_ = true;
    Vec3 world_gravity_vec_{0.0f, -9.81f, 0.0f};
    bool sec_sim_rigid_ = true;
    bool sec_sim_fracture_ = true;
    std::vector<CraftEntity> editor_sim_snapshot_;
    // ---- NOVA Engineering Fracture Pipeline (Mega-Batched 1 Draw Call/Wall <-> Jolt 5.2!) ----
    struct PlacedFractureWall {
        std::shared_ptr<const physics::FractureAsset> asset;
        Vec3 position{0.0f, 0.0f, 0.0f};
        math::Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
        f32 ground_y = 0.0f;
        Vec3 half_extents{1.8f, 1.35f, 0.16f};
        bool anchor_to_ground = true;
        physics::FractureInstanceId runtime_id = physics::kInvalidFractureInstance;
        // Out-of-the-Box Mega-Batched GPU Mesh (1 draw call for ALL 50..300 pieces of this wall/tower!)
        renderer::MeshId mega_mesh{};
        renderer::MaterialId mega_mat{};
        std::vector<renderer::Vertex> base_verts;
        std::vector<renderer::Vertex> world_verts;
        std::vector<u32> piece_vert_offset;
        std::vector<u32> piece_vert_count;
        std::vector<Vec3> piece_last_pos;
        std::vector<math::Quat> piece_last_rot;
        bool is_glass = false;
    };
    physics::FractureSystem fracture_sys_{};
    std::unique_ptr<physics::FractureBodyBackend> fracture_backend_;
    std::unique_ptr<physics::FractureBridge> fracture_bridge_;
    std::unique_ptr<physics::JoltBuoyancy> jolt_buoyancy_;
    f32 buoyancy_sim_time_ = 0.0f;
    bool gpu_ocean_enabled_ = false;
    bool gpu_swe_enabled_ = false;
    void set_gpu_water_enabled(bool ocean, bool swe) noexcept {
        gpu_ocean_enabled_ = ocean;
        gpu_swe_enabled_ = swe;
    }
    int ocean_preset_idx_ = 1; // 0=Calm, 1=Moderate, 2=Storm, 3=Swell, 4=Lake, 5=Bay
    physics::OceanParams studio_ocean_params_{};
    std::vector<PlacedFractureWall> fracture_placed_;
    bool fracture_arena_active_ = false;
    [[nodiscard]] bool is_fracture_arena_active() const noexcept { return fracture_arena_active_; }
    physics::FracturePattern fracture_ui_pattern_ = physics::FracturePattern::Clustered;
    f32 fracture_ui_cells_ = 64.0f;
    f32 fracture_ui_tnt_kg_ = 5.0f; // TNT-equivalent charge (kg) for DETONATE / wall blasts

    // ---- HOUDINI-GRADE HIGH-OPTIMIZED MICRO-DEBRIS (1 Draw Call) + SCULPTED VOLUMETRIC DUST (Zero-Overdraw Cap!) ----
    static constexpr u32 kMaxHoudiniChips = 1024u;
    static constexpr u32 kMaxHoudiniDust  = 96u; // 96 sculpted self-shadowed billows -> 0.18ms GPU instead of 2.24ms overdraw!
    struct HoudiniChip {
        Vec3 pos{0, -100, 0}, vel{0, 0, 0}, axis{0, 1, 0}, tint{0.72f, 0.70f, 0.66f};
        f32 angle = 0.0f, ang_vel = 0.0f, scale = 0.05f, age = 0.0f, life = 12.0f;
        bool active = false, settled = false;
    };
    struct HoudiniDust {
        Vec3 pos{0, -100, 0}, vel{0, 0, 0}, tint{0.68f, 0.67f, 0.64f};
        f32 r0 = 0.25f, r1 = 1.6f, age = 0.0f, life = 3.5f, opacity = 0.55f, seed = 0.0f, kind = 0.0f;
        bool active = false;
    };
    std::array<HoudiniChip, kMaxHoudiniChips> houdini_chips_{};
    std::array<HoudiniDust, kMaxHoudiniDust>  houdini_dust_{};
    std::vector<renderer::Vertex> houdini_chips_verts_;
    renderer::MeshId houdini_chips_mesh_{};
    renderer::MaterialId houdini_chips_mat_{};
    u32 houdini_chip_cursor_ = 0u;
    u32 houdini_dust_cursor_ = 0u;
    u32 houdini_active_chips_ = 0u;
    u32 houdini_active_dust_ = 0u;
    u64 houdini_rng_ = 0xC0FFEE987654321ull;
    std::unordered_map<u32, f32> fracture_prev_cluster_y_;

    void clear_houdini_fx() {
        for (auto& c : houdini_chips_) c.active = false;
        for (auto& d : houdini_dust_) d.active = false;
        houdini_active_chips_ = 0u;
        houdini_active_dust_ = 0u;
        houdini_chip_cursor_ = 0u;
        houdini_dust_cursor_ = 0u;
        fracture_prev_cluster_y_.clear();
    }

    void clear_fracture_placed() {
        fracture_bridge_.reset();
        fracture_backend_.reset();
        fracture_sys_.clear();
        fracture_placed_.clear();
        clear_houdini_fx();
        fracture_arena_active_ = false;
    }
    int wall_tool_mode = 1;       // 0 = Select/Gizmo, 1 = Paint Crack Heatmap, 2 = Live Click Impact
    bool wall_show_heatmap = false;
    f32 wall_brush_radius = 0.42f;
    f32 wall_crack_speed = 2.6f;
    f32 wall_brittleness = 1.0f;
    bool wall_anchor_sides = true;
    f32 wall_last_sim_ms_ = 0.0f;
    f32 wall_audio_cooldown_ = 0.0f;
    bool wall_hover_valid_ = false;
    math::Vec2 wall_hover_local_{0.0f, 1.0f};
    f32 wall_blast_radius = 0.68f;
    f32 wall_blast_impulse = 6.2f;
    audio::SpatialAudioWorld audio_world_{};
    ::guerrilla::WinAudioOutput audio_out_{};
    f64 audio_sample_accum_ = 0.0;
    bool weapon_sfx_loaded_ = false;
    std::shared_ptr<audio::AudioClip> ak_fire_clip_;
    std::shared_ptr<audio::AudioClip> ak_reload_clip_;
    std::shared_ptr<audio::AudioClip> sfx_metal_hit_;
    std::shared_ptr<audio::AudioClip> sfx_stone_hit_;
    std::shared_ptr<audio::AudioClip> sfx_water_hit_;
    std::shared_ptr<audio::AudioClip> sfx_water_ambient_;
    std::array<std::shared_ptr<audio::AudioClip>, 4> sfx_footsteps_stone_;
    std::array<std::shared_ptr<audio::AudioClip>, 3> sfx_footsteps_water_;
    audio::VoiceId ak_reload_voice_{};
    audio::VoiceId water_ambient_voice_{};
    std::array<audio::VoiceId, 8> ak_fire_voices_{};
    u32 ak_fire_slot_ = 0;
    u32 footstep_idx_ = 0;
    std::shared_ptr<audio::AudioClip> impact_clip_;
    std::shared_ptr<audio::AudioClip> whistle_clip_;
    std::shared_ptr<audio::AudioClip> boom_clip_;
    std::shared_ptr<audio::AudioClip> debris_clip_;
    std::array<f32, 4096> audio_mix_buf_{};
    f32 sfx_master_vol_ = 0.90f;
    bool sfx_enabled_ = true;
    f32 audio_meter_l = 0.0f;
    f32 audio_meter_r = 0.0f;
    f32 audio_gain = 1.0f;
    std::vector<CraftEntity> entities;
    int selected = -1;
    std::string status_toast;
    f32 toast_timer = 0.0f;
    std::filesystem::path current_scene_path;
    std::filesystem::path current_project_manifest;
    std::filesystem::path current_project_root;
    std::string current_project_name;
    bool project_active = false;
    bool project_hub = false;
    bool scene_dirty = false;

    [[nodiscard]] bool has_unsaved_changes() const noexcept {
        return scene_dirty || conversion_pending_save_ || (!loading_scene_ && (import_job_ != nullptr || !import_queue_.empty()));
    }
    void request_close_confirmation() noexcept {
        pending_project_action_ = ProjectAction::ExitApp;
        show_exit_dialog_ = true;
    }

    [[nodiscard]] f32 recommended_z_far() const noexcept {
        f32 max_span = 140.0f;
        for (const auto& e : entities) {
            if (!e.visible) continue;
            const f32 r = e.bounding_radius();
            const f32 dist_origin = math::length(e.world_center()) + r;
            max_span = std::max(max_span, dist_origin);
        }
        return std::clamp(max_span * 5.0f, 800.0f, 6000.0f);
    }

    void focus_entity(int idx, const Vec3* current_cam_pos = nullptr) noexcept {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        const auto& e = entities[static_cast<usize>(idx)];
        const Vec3 center = e.world_center();
        const f32 rad = std::max(e.bounding_radius(), 0.45f);
        const f32 dist = std::clamp(rad * 2.35f, 1.85f, 420.0f);

        Vec3 target_pos{};
        if (current_cam_pos) {
            // Approach smoothly from current viewing side (never whips awkwardly behind walls!)
            Vec3 from_obj = *current_cam_pos - center;
            const f32 horiz_len = std::hypot(from_obj.x, from_obj.z);
            Vec3 approach_dir = (horiz_len > 0.15f)
                ? math::normalize(Vec3{from_obj.x, std::max(from_obj.y, horiz_len * 0.34f), from_obj.z})
                : math::normalize(Vec3{0.62f, 0.42f, 0.72f});
            target_pos = center + approach_dir * dist;
        } else {
            target_pos = center + Vec3{dist * 0.62f, std::max(dist * 0.42f, 1.4f), dist * 0.72f};
        }
        target_pos.y = std::max(target_pos.y, ground_height_at(target_pos.x, target_pos.z) + 0.45f);

        const Vec3 to_c = math::normalize(center - target_pos);
        glide_target_pos = target_pos;
        glide_target_yaw = std::atan2(to_c.z, to_c.x);
        glide_target_pitch = std::clamp(std::asin(std::clamp(to_c.y, -0.98f, 0.98f)), -1.42f, 1.42f);
        glide_duration = 0.44f;
        camera_glide_start_req = true;

        // Also center 2D Ortho CAD panes cleanly on the focused object!
        for (auto& op : ortho_panes_) {
            if (op.axis == OrthoAxis::Top)        op.pan = {center.x, -center.z};
            else if (op.axis == OrthoAxis::Front) op.pan = {center.x, center.y};
            else                                  op.pan = {center.z, center.y};
        }

        editor_fly_speed = std::clamp(rad * 0.45f, 4.5f, 95.0f);
        toast(std::format("Focusing {} ({:.1f}m)", e.name, rad * 2.0f));
    }

    void toggle_entity_visible(int idx, renderer::WorldRenderer& world) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        push_undo();
        auto& e = entities[static_cast<usize>(idx)];
        e.visible = !e.visible;
        if (e.group_id != 0) {
            for (auto& o : entities) {
                if (o.group_id == e.group_id) o.visible = e.visible;
            }
        }
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        const bool blocks_now = render_controls.player_collision && e.has_collider &&
                                (e.visible || render_controls.collide_when_hidden);
        toast(std::format("{}: {}  (Player Collision: {})",
                          e.visible ? "Shown" : "Hidden", e.name, blocks_now ? "ACTIVE" : "OFF / WALK-THROUGH"));
    }

    void toggle_entity_collider(int idx) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        push_undo();
        auto& e = entities[static_cast<usize>(idx)];
        e.has_collider = !e.has_collider;
        if (e.group_id != 0) {
            for (auto& o : entities) {
                if (o.group_id == e.group_id) o.has_collider = e.has_collider;
            }
        }
        toast(std::format("Player Collision {}: {}", e.has_collider ? "ACTIVE [ON]" : "DISABLED [OFF]", e.name));
    }

    void show_all_entities(renderer::WorldRenderer& world) {
        push_undo();
        int count = 0;
        for (auto& e : entities) {
            if (!e.visible || e.vgeo_slice_mask != ~0ull) ++count;
            e.visible = true;
            e.vgeo_slice_mask = ~0ull;
        }
        solo_active_ = false;
        solo_backup_.clear();
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast(count > 0 ? std::format("Restored {} hidden items/layers", count) : "All items already visible");
    }

    void solo_selected(renderer::WorldRenderer& world) {
        if (solo_active_) {
            push_undo();
            if (solo_backup_.size() == entities.size()) {
                for (usize i = 0; i < entities.size(); ++i) entities[i].visible = solo_backup_[i];
            } else {
                for (auto& e : entities) e.visible = true;
            }
            solo_active_ = false;
            solo_backup_.clear();
            solo_target_name_.clear();
            world.invalidate_contact_ao();
            world.invalidate_shadows();
            toast("Exited Isolate / Solo mode (all objects restored)");
            return;
        }
        if (selected < 0 || selected >= static_cast<int>(entities.size())) {
            toast("Select an object first, then press [I] to Isolate");
            return;
        }
        push_undo();
        solo_backup_.resize(entities.size());
        const u32 sel_grp = entities[static_cast<usize>(selected)].group_id;
        for (usize i = 0; i < entities.size(); ++i) {
            solo_backup_[i] = entities[i].visible;
            const bool keep = (static_cast<int>(i) == selected) || (sel_grp != 0 && entities[i].group_id == sel_grp);
            entities[i].visible = keep;
        }
        solo_active_ = true;
        solo_target_name_ = entities[static_cast<usize>(selected)].name;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast("Isolated: " + solo_target_name_ + "  ([I] Exit | Alt+RMB Orbit)");
    }

    void delete_entity(int idx, renderer::WorldRenderer& world) {
        if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
        const auto& target = entities[static_cast<usize>(idx)];
        if (target.is_static_village) {
            toast("Village base layer cannot be deleted (use Hide [H] instead!)");
            return;
        }
        if (target.locked) {
            toast("Object is locked — unlock [L] first");
            return;
        }
        push_undo();
        const u32 grp = target.group_id;
        const std::string nm = target.name;
        ensure_entity_guids(); // push_undo skips this during Play
        const std::vector<u64> guids_before = entity_guid_list();
        if (grp != 0) {
            for (const auto& e : entities) {
                if (e.group_id == grp && e.kind == EntityKind::Cloth) cleanup_deleted_cloth(e.guid, world);
                if (e.group_id == grp && e.kind == EntityKind::Terrain) {
                    terrain_runtimes_.erase(e.guid);
                    terrain_sculpt_.active = false;
                }
            }
            std::erase_if(entities, [grp](const CraftEntity& e) { return e.group_id == grp; });
        } else {
            if (entities[static_cast<usize>(idx)].kind == EntityKind::Cloth) {
                cleanup_deleted_cloth(entities[static_cast<usize>(idx)].guid, world);
            }
            if (entities[static_cast<usize>(idx)].kind == EntityKind::Terrain) {
                terrain_runtimes_.erase(entities[static_cast<usize>(idx)].guid);
                terrain_sculpt_.active = false;
            }
            entities.erase(entities.begin() + idx);
        }
        remap_entity_refs(guids_before); // was: selected = min(selected, size - 1), which re-pointed it
        physics_world_dirty_ = true;
        rigid_world_.wake_all();
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast("Deleted " + nm);
    }

    void duplicate_selected_entities(renderer::WorldRenderer& world) {
        if (selected < 0 || selected >= static_cast<int>(entities.size())) return;

        // Collect selected roots (single-select or multi-select).
        std::vector<int> seeds;
        if (multi_selected_.size() > 1u && multi_selected_.contains(selected)) {
            seeds.assign(multi_selected_.begin(), multi_selected_.end());
            std::sort(seeds.begin(), seeds.end());
        } else {
            seeds.push_back(selected);
        }

        // Expand any grouped entity (group_id != 0) to include all sibling parts once,
        // and assign each duplicated group a brand-new unique group_id so the copy is
        // 100% independent of the original (never moves or deletes together with it!).
        std::vector<int> src_indices;
        std::unordered_set<int> seen_idx;
        std::unordered_map<u32, u32> group_remap;
        auto add_index = [&](int idx) {
            if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
            const auto& e = entities[static_cast<usize>(idx)];
            if (e.is_static_village || e.locked) return;
            if (e.group_id != 0u) {
                if (group_remap.find(e.group_id) == group_remap.end()) {
                    group_remap[e.group_id] = next_group_id_++;
                    for (usize i = 0; i < entities.size(); ++i) {
                        const auto& sib = entities[i];
                        if (sib.group_id == e.group_id && !sib.is_static_village && !sib.locked) {
                            const int si = static_cast<int>(i);
                            if (seen_idx.insert(si).second) src_indices.push_back(si);
                        }
                    }
                }
            } else if (seen_idx.insert(idx).second) {
                src_indices.push_back(idx);
            }
        };
        for (int idx : seeds) add_index(idx);
        if (src_indices.empty()) return;

        // Compute one shared offset per group so all multi-primitive parts stay aligned.
        std::unordered_map<u32, f32> group_offset;
        for (int idx : src_indices) {
            const auto& src = entities[static_cast<usize>(idx)];
            if (src.group_id != 0u) {
                const f32 off = std::max(0.9f, src.bounding_radius() * 0.5f);
                auto& g_off = group_offset[src.group_id];
                g_off = std::max(g_off, off);
            }
        }

        push_undo(seeds.size() > 1u
                      ? ("Duplicate " + std::to_string(seeds.size()) + " objects")
                      : ("Duplicate " + entities[static_cast<usize>(selected)].name));

        entities.reserve(entities.size() + src_indices.size());

        std::vector<int> new_primary_indices;
        std::unordered_map<u32, int> group_rep_idx;
        int new_selected = -1;

        for (int idx : src_indices) {
            if (entities[static_cast<usize>(idx)].kind == EntityKind::Cloth) {
                bind_cloth(world, entities[static_cast<usize>(idx)]);
                sync_cloth_props_to_entity(entities[static_cast<usize>(idx)]);
            }
            CraftEntity dup = entities[static_cast<usize>(idx)];
            const u32 old_gid = dup.group_id;
            dup.guid = 0u;
            dup.phys.body_id = physics::kInvalidBody;
            dup.fracture_asset_slot = ~0u;
            dup.fracture_piece_idx = ~0u;
            if (dup.kind == EntityKind::PlayerPawn) dup.pawn->active_spawn = false;
            if (dup.smart->enabled) {
                dup.smart->prefab_instance_id = next_prefab_instance_id_++;
                dup.smart->destroyed = false;
                dup.smart->health = dup.smart->max_health;
                dup.smart->is_open = false;
                dup.smart->state_t = 0.0f;
                dup.smart->rest_captured = false;
                dup.smart->alert_active = false;
            }
            if (old_gid != 0u) {
                dup.group_id = group_remap[old_gid];
            }
            dup.name += "_copy";
            const f32 off_x = (old_gid != 0u) ? group_offset[old_gid]
                                              : std::max(0.9f, dup.bounding_radius() * 0.5f);
            dup.position.x += off_x;

            // Allocate independent GPU mesh buffers for mutable PolyMesh / GridBox / Sculpted Terrain.
            if (dup.poly_mesh.has_value() && !dup.poly_mesh->empty()) {
                dup.mesh = {};
                dup.poly_slot_meshes.clear();
                sync_poly_mesh_to_gpu(dup, world);
            } else if (dup.kind == EntityKind::GridBox && dup.mesh.id != 0u && dup.group_id == 0u) {
                dup.mesh = world.upload(renderer::make_grid_box_mesh(*dup.grid_box_cfg, false));
            } else if (dup.kind == EntityKind::Terrain) {
                const u64 src_guid = entities[static_cast<usize>(idx)].guid;
                dup.guid = next_entity_guid_++;
                dup.mesh = {};
                auto src_tr = terrain_runtimes_.find(src_guid);
                if (src_tr != terrain_runtimes_.end()) {
                    TerrainRuntime copy_tr{};
                    copy_tr.hf = src_tr->second.hf;
                    copy_tr.hf.clear_history();
                    terrain_runtimes_.emplace(dup.guid, std::move(copy_tr));
                    rebuild_terrain_mesh(world, dup, true);
                } else {
                    (void)ensure_terrain_runtime(world, dup);
                }
            }

            entities.push_back(std::move(dup));
            const int new_idx = static_cast<int>(entities.size()) - 1;
            if (idx == selected) new_selected = new_idx;
            if (old_gid == 0u) {
                new_primary_indices.push_back(new_idx);
            } else {
                auto [it, inserted] = group_rep_idx.emplace(old_gid, new_idx);
                if (idx == selected) it->second = new_idx;
            }
        }
        for (const auto& [og, rep] : group_rep_idx) new_primary_indices.push_back(rep);

        // Select ONLY the newly duplicated object(s) and clear any stale original index from multi_selected_!
        gizmo_multi_starts_.clear();
        active_gizmo_axis_ = -1;
        if (new_primary_indices.size() <= 1u) {
            select_single(new_selected >= 0 ? new_selected : new_primary_indices.front());
        } else {
            multi_selected_.clear();
            for (int nidx : new_primary_indices) multi_selected_.insert(nidx);
            selected = (new_selected >= 0) ? new_selected : new_primary_indices.back();
        }
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast(new_primary_indices.size() > 1u
                  ? ("Duplicated " + std::to_string(new_primary_indices.size()) + " objects")
                  : "Duplicated object");
    }

    void init(renderer::WorldRenderer& world, const village::VillageMaterials& mats,
              renderer::MeshId wall_mesh, renderer::MeshId dirt_mesh, renderer::MeshId mud_mesh,
              renderer::MeshId forest_mesh, renderer::MeshId wood_mesh, renderer::MeshId bark_mesh) {
        // Start dedicated TIME_CRITICAL 48kHz real-time hardware audio thread (5.33ms blocks, zero FPS coupling!)
        (void)audio_out_.start([this](std::span<f32> stereo, u32 sr) {
            // A paused game pauses the Effects / Voice / Ambient buses (Phase I.1): music and menu sounds go on.
            if (!sfx_enabled_) {
                std::fill(stereo.begin(), stereo.end(), 0.0f);
                return;
            }
            audio_world_.set_master_gain(audio_output_gain());
            audio_world_.mix(stereo, sr);
        });
        ensure_weapon_audio_loaded();
        load_recent_projects();
        mats_ = mats;
        village_meshes_ = {wall_mesh, dirt_mesh, mud_mesh, forest_mesh, wood_mesh, bark_mesh};
        mat_palette_ = {
            {"WALL",   mats.stone_wall},
            {"WOOD",   mats.wood_props},
            {"BARK",   mats.tree_bark},
            {"DIRT",   mats.dirt_road},
            {"MUD",    mats.mud_patches},
            {"FOREST", mats.forest_floor},
        };

        // Upload clean PBR Drag-and-Drop prefab meshes + Plane + Light Orb + Procedural Limestone Paver PBR
        ensure_limestone_paver_material(world, 1024u, limestone_seed_);
        mat_palette_.push_back({"LIMESTONE", limestone_paver_mat_});
        m_limestone_tile_  = world.upload(make_pbr_plane(7.2f, 2, 2.0f)); // exact 2x2 seamless 3.6m tiles
        m_limestone_floor_ = world.upload(make_pbr_plane(72.0f, 20, 20.0f)); // exact 72m / 3.6m = 20x20 tiles
        {
            renderer::MeshData sp = renderer::make_icosphere(3);
            for (auto& v : sp.vertices) {
                v.position = v.position * 0.45f;
                const f32 u = 0.5f + std::atan2(v.normal.z, v.normal.x) / (2.0f * math::kPi);
                const f32 vv = 0.5f - std::asin(std::clamp(v.normal.y, -1.0f, 1.0f)) / math::kPi;
                v.uv = {u * 0.5f, vv * 0.25f};
                const Vec3 t = math::normalize(Vec3{-v.normal.z, 0.0f, v.normal.x + 1e-5f});
                v.tangent = {t.x, t.y, t.z, 1.0f};
                v.color = {1.0f, 1.0f, 1.0f, 0.0f};
            }
            m_test_sphere_ = world.upload(sp);
        }
        m_wall_blk_ = world.upload(make_pbr_cube(1.8f, 1.2f, 0.65f));
        m_crate_    = world.upload(make_pbr_cube(0.85f, 0.85f, 0.85f));
        m_pillar_   = world.upload(make_pbr_cylinder(0.24f, 2.2f, 20));
        m_boulder_  = world.upload(make_pbr_boulder(0.65f, 0.45f, 0.55f));
        m_slab_     = world.upload(make_pbr_cube(2.2f, 0.25f, 2.2f));
        m_moss_     = world.upload(make_pbr_boulder(0.85f, 0.35f, 0.75f));
        m_plaster_  = world.upload(make_pbr_cube(2.4f, 2.6f, 2.4f));
        m_puddle_   = world.upload(make_mirror_puddle_mesh(1.1f));
        m_plane_    = world.upload(make_pbr_plane(16.0f, 16));
        // Emissive explosion / missile / crater meshes for District Strike Level
        m_highway_ground_ = world.upload(guerrilla_strike::build_district_highway_mesh());
        m_fireball_ = world.upload(make_light_orb(1.0f, {1.0f, 0.42f, 0.08f}));
        {
            renderer::MeshData ms = renderer::make_cylinder(16, 0.14f, 0.06f, 1.85f);
            for (auto& v : ms.vertices) v.color = {1.0f, 0.72f, 0.22f, 8.0f}; // MAT_EMISSIVE blazing rocket
            m_missile_ = world.upload(ms);
        }
        {
            renderer::MeshData cr = renderer::make_cylinder(32, 1.0f, 1.0f, 0.045f);
            for (auto& v : cr.vertices) v.color = {0.06f, 0.05f, 0.045f, 12.0f}; // scorch crater disc
            m_crater_ = world.upload(cr);
        }
        m_bottle_      = world.upload(make_bottle_shell());
        m_cup_         = world.upload(make_drinking_cup());
        m_cup_liquid_  = world.upload(make_cup_liquid());
        m_pour_stream_ = world.upload(make_pour_stream());
        m_ice_         = world.upload(make_ice_cube());
        m_cork_        = world.upload(make_cork_stopper());
        m_light_    = world.upload(make_light_orb(0.28f, {1.0f, 0.82f, 0.48f}));
        // Dedicated smooth 3D physics test sphere (radius 0.5m centered at origin) + Steel & Rubber PBR materials!
        {
            renderer::MeshData sp = renderer::make_icosphere(3);
            for (auto& v : sp.vertices) {
                v.position = v.position * 0.5f;
                v.color = {1.0f, 1.0f, 1.0f, 0.0f};
            }
            m_phys_sphere_ = world.upload(sp);
            renderer::PbrMaterial steel{};
            steel.base_color_factor = {0.72f, 0.76f, 0.82f, 1.0f};
            steel.metallic = 0.96f;
            steel.roughness = 0.16f;
            mat_steel_ball_ = world.add_material(steel);
            renderer::PbrMaterial rubber{};
            rubber.base_color_factor = {0.92f, 0.16f, 0.14f, 1.0f};
            rubber.metallic = 0.0f;
            rubber.roughness = 0.34f;
            mat_rubber_ball_ = world.add_material(rubber);
            mat_wood_crate_ = mats.wood_props;
        }
        // Unreal-style 3D Cine Camera Actor mesh (facing -Z local: smooth studio matte graphite + lens + handle, MAT_CLAY=12)
        {
            renderer::MeshData cm;
            const Vec4 body_col{0.11f, 0.13f, 0.18f, 12.0f};
            const Vec4 lens_col{0.22f, 0.56f, 0.96f, 12.0f};
            const Vec4 accent_col{0.72f, 0.42f, 0.98f, 12.0f};
            renderer::append(cm, renderer::make_cube(1.0f), math::scale({0.34f, 0.24f, 0.48f}), body_col);
            renderer::append(cm, renderer::make_cube(1.0f), math::translate({0.0f, 0.18f, 0.02f}) * math::scale({0.08f, 0.08f, 0.30f}), accent_col);
            renderer::append(cm, renderer::make_cylinder(16, 0.11f, 0.15f, 0.24f),
                             math::translate({0.0f, 0.0f, -0.24f}) * math::rotate({1, 0, 0}, math::radians(-90.0f)), lens_col);
            m_cine_cam_ = world.upload(cm);
        }
        // Unreal-style 3D Player Pawn / PlayerStart character proxy (clean smooth studio MAT_CLAY=12 — zero plaster bump!)
        {
            renderer::MeshData pm;
            const Vec4 suit_col{0.14f, 0.78f, 0.54f, 12.0f};
            const Vec4 head_col{0.86f, 0.92f, 0.98f, 12.0f};
            const Vec4 visor_col{0.18f, 0.88f, 1.00f, 12.0f};
            const Vec4 base_col{0.16f, 0.92f, 0.58f, 12.0f};
            // Base pad
            renderer::append(pm, renderer::make_cylinder(20, 0.42f, 0.42f, 0.06f), math::Mat4::identity(), base_col);
            // Torso / legs capsule approximation
            renderer::append(pm, renderer::make_cylinder(16, 0.26f, 0.30f, 1.18f), math::translate({0.0f, 0.06f, 0.0f}), suit_col);
            // Head
            renderer::append(pm, renderer::make_icosphere(2), math::translate({0.0f, 1.48f, 0.0f}) * math::scale({0.20f, 0.22f, 0.20f}), head_col);
            // Forward visor (clearly marks facing direction -Z!)
            renderer::append(pm, renderer::make_cube(1.0f), math::translate({0.0f, 1.50f, -0.17f}) * math::scale({0.24f, 0.09f, 0.08f}), visor_col);
            m_player_pawn_ = world.upload(pm);
        }
        // Glowing visual emitter proxies for MegaLights Rect Neon Billboards & Lamp Fixtures (casts_shadow = false!)
        {
            renderer::MeshData panel = renderer::make_cube(1.0f);
            for (auto& v : panel.vertices) {
                v.position.x *= 2.0f;
                v.position.y *= 2.0f;
                v.position.z *= 0.08f;
                v.color = {1.0f, 1.0f, 1.0f, 0.0f};
            }
            m_rect_panel_ = world.upload(panel);
            const std::array<Vec3, 6> pal = {{
                {1.00f, 0.68f, 0.26f}, // 0: Warm Sodium StreetLamp
                {0.85f, 0.94f, 1.00f}, // 1: Crisp LED White
                {0.10f, 0.88f, 1.00f}, // 2: Neon Cyan
                {1.00f, 0.16f, 0.62f}, // 3: Hot Magenta
                {1.00f, 0.48f, 0.12f}, // 4: Amber Gold
                {0.14f, 1.00f, 0.52f}, // 5: Neon Emerald
            }};
            for (usize i = 0; i < pal.size(); ++i) {
                renderer::PbrMaterial em;
                em.base_color_factor = {pal[i].x, pal[i].y, pal[i].z, 1.0f};
                em.emissive_factor = pal[i] * 1.35f;
                em.metallic = 0.0f;
                em.roughness = 0.25f;
                emissive_mats_[i] = world.add_material(em);
            }
        }

        auto thumb_of = [&](renderer::MaterialId id) -> rhi::TextureHandle {
            const auto* m = world.get_material(id);
            return m ? m->base_color : rhi::TextureHandle{};
        };

        {
            renderer::GridBoxConfig gb_def{};
            gb_def.resolution = 256u; // fast <4ms boot thumbnail for Content Browser drag-and-drop
            m_grid_box_prefab_ = world.upload(renderer::make_grid_box_mesh(gb_def, false));
            const renderer::GridBoxPbrMaps gb_maps = renderer::make_grid_box_maps(gb_def);
            mat_grid_box_prefab_ = upload_grid_box_material(world, gb_def, gb_maps);
        }

        prefabs_ = {
            {"Grid Box 1m", "PBR Test Box", m_grid_box_prefab_, mat_grid_box_prefab_, thumb_of(mat_grid_box_prefab_), {1, 1, 1}, {0, 0.50f, 0}, {0.50f, 0.50f, 0.50f}, 0.0f, 0.024f, true, true, {0.96f, 0.46f, 0.10f, 1}, EntityKind::GridBox},
            {"Player Pawn", "Drag & Play", m_player_pawn_, {},             {},                         {1, 1, 1}, {0, 0.88f, 0}, {0.42f, 0.88f, 0.42f}, 0.0f, 0.0f,   true,  false, {0.16f, 0.86f, 0.56f, 1}, EntityKind::PlayerPawn},
            {"Cine Camera", "Film Camera",  m_cine_cam_,    {},             {},                         {1, 1, 1}, {0, 0.0f,  0}, {0.32f, 0.24f, 0.42f}, 1.5f, 0.0f,   false, false, {0.68f, 0.46f, 0.98f, 1}, EntityKind::CineCamera},
            {"Limestone",   "Paver PBR",   m_limestone_tile_, limestone_paver_mat_, thumb_of(limestone_paver_mat_), {1, 1, 1}, {0, 0.02f, 0}, {3.60f, 0.05f, 3.60f}, 0.0f, 0.0f,   false, false, {0.74f, 0.62f, 0.48f, 1}},
            {"Stone Wall",  "PBR + POM",   m_wall_blk_, mats.stone_wall,   thumb_of(mats.stone_wall),   {1, 1, 1}, {0, 0.60f, 0}, {0.90f, 0.60f, 0.32f}, 0.0f, 0.032f, true,  true,  {0.82f, 0.62f, 0.42f, 1}},
            {"Wood Crate",  "PBR Planks",  m_crate_,    mats.wood_props,   thumb_of(mats.wood_props),   {1, 1, 1}, {0, 0.42f, 0}, {0.42f, 0.42f, 0.42f}, 0.0f, 0.022f, true,  true,  {0.62f, 0.45f, 0.28f, 1}},
            {"Bark Pillar", "3D Log",      m_pillar_,   mats.tree_bark,    thumb_of(mats.tree_bark),    {1, 1, 1}, {0, 1.10f, 0}, {0.26f, 1.10f, 0.26f}, 0.0f, 0.028f, true,  true,  {0.48f, 0.36f, 0.24f, 1}},
            {"Mud Rock",    "Wet PBR",     m_boulder_,  mats.mud_patches,  thumb_of(mats.mud_patches),  {1, 1, 1}, {0, 0.30f, 0}, {0.62f, 0.38f, 0.52f}, 0.0f, 0.026f, true,  true,  {0.35f, 0.28f, 0.22f, 1}},
            {"Dirt Slab",   "Gravel Pad",  m_slab_,     mats.dirt_road,    thumb_of(mats.dirt_road),    {1, 1, 1}, {0, 0.12f, 0}, {1.10f, 0.14f, 1.10f}, 0.0f, 0.024f, true,  true,  {0.58f, 0.46f, 0.32f, 1}},
            {"Moss Stone",  "Forest PBR",  m_moss_,     mats.forest_floor, thumb_of(mats.forest_floor), {1, 1, 1}, {0, 0.22f, 0}, {0.82f, 0.32f, 0.72f}, 0.0f, 0.025f, true,  true,  {0.32f, 0.42f, 0.22f, 1}},
            {"Stone Block", "Modular",     m_plaster_,  mats.stone_wall,   thumb_of(mats.stone_wall),   {1, 1, 1}, {0, 1.30f, 0}, {1.20f, 1.30f, 1.20f}, 0.0f, 0.030f, true,  true,  {0.78f, 0.68f, 0.56f, 1}},
            {"SSR Puddle",  "Live Mirror", m_puddle_,   {},                {},                          {1, 1, 1}, {0, 0.04f, 0}, {1.10f, 0.06f, 1.35f}, 0.0f, 0.0f,   false, false, {0.32f, 0.60f, 0.92f, 1}},
        };

        load_village_scene(world);
    }

    // Hour of the day at which the sun reaches `elevation_deg` on an orbit whose noon elevation is `tilt_deg`
    // (afternoon side). Presets are defined by sun elevation, so they stay correct for any orbit tilt.
    [[nodiscard]] static f32 hour_for_sun_elevation(f32 elevation_deg, f32 tilt_deg) noexcept {
        const f32 s = std::sin(math::radians(elevation_deg)) / std::max(std::sin(math::radians(std::clamp(tilt_deg, 15.0f, 88.0f))), 1e-3f);
        const f32 h_ang = std::acos(std::clamp(s, -1.0f, 1.0f));
        return 12.0f + h_ang * (12.0f / math::kPi);
    }

    // Lighting presets. Every preset sets EVERY sky / atmosphere / cloud / camera field it depends on, so the
    // result never depends on what was active before. ids are stable (saved in scenes):
    //   0 Golden Hour, 1 Day, 2 Sunset, 3 Night, 4 Studio, 5 Neutral, 6 Overcast.
    // Outdoor presets (0,1,2,3,6) use the physical sky: sun colour, sky colours and ambient come from the
    // atmosphere model for the chosen sun elevation; the preset picks sun position, haze, clouds and camera.
    void apply_sky_preset(int preset) noexcept {
        sky.preset_id = preset;
        scene_dirty = true;
        hdri_studio_.active = false;
        rose_hdri_uploaded_mode_ = -1;
        megalights_showcase_ = false;
        sky.animate_day_cycle = false;
        sky.hdri_path.clear();
        sky.hdri_intensity = 1.0f;
        sky.hdri_bg_brightness = 1.0f;
        sky.sky_gain = 1.0f;
        sky.atmo_air = 1.0f;
        sky.atmo_ozone = 1.0f;
        sky.cloud_size = 1.0f;
        sky.cloud_spread = 1.0f;
        sky.cloud_altitude = 1.8f;
        sky.temperature = 0.0f;
        sky.tint = 0.0f;
        sky.shadow_lift = 0.0f;
        sky.lumina_living = 0.0f;
        sky.saturation = 1.0f;
        sky.contrast = 1.0f;
        sky.tonemap_mode = 3; // NOVA Look
        sky.sun_azimuth = 135.0f;
        sky.sun_tilt = 62.0f;
        auto outdoor = [&](f32 elevation_deg, f32 softness, f32 dust, f32 clouds, f32 cloud_density, f32 fog,
                           f32 exposure, f32 auto_exp, f32 bloom) {
            sky.dynamic_360_sky = true;
            sky.sun_hour = hour_for_sun_elevation(elevation_deg, sky.sun_tilt);
            sky.sun_softness = softness;
            sky.atmo_dust = dust;
            sky.cloud_coverage = clouds;
            sky.cloud_density = cloud_density;
            sky.fog_density = fog;
            sky.exposure = exposure;
            sky.auto_exposure = auto_exp;
            sky.bloom = bloom;
        };
        switch (preset) {
        case 1: // Day: high sun (~50 deg), clear air, crisp shadows
            outdoor(50.0f, 0.0050f, 0.80f, 0.30f, 0.90f, 0.00020f, 0.88f, 0.15f, 0.06f);
            break;
        case 0: // Golden Hour: sun ~9 deg, warm haze, long soft-edged shadows
            outdoor(9.0f, 0.0065f, 1.20f, 0.35f, 1.00f, 0.00035f, 0.92f, 0.20f, 0.08f);
            break;
        case 2: // Sunset: sun on the horizon (~1.5 deg), dusty air lights the clouds
            outdoor(1.5f, 0.0090f, 1.50f, 0.40f, 1.00f, 0.00050f, 0.98f, 0.25f, 0.10f);
            sky.contrast = 1.04f;
            break;
        case 7: // Runway Sunset: sun ON the horizon, clean deep-blue air (low dust), golden cloud undersides,
                // punchy grade. Pair with the Wet Runway floor (the Inspector button sets both).
            outdoor(1.2f, 0.0080f, 0.65f, 0.42f, 1.15f, 0.00025f, 1.00f, 0.25f, 0.14f);
            sky.atmo_air = 1.20f;
            sky.contrast = 1.12f;
            sky.saturation = 1.08f;
            sky.temperature = 0.08f;
            sky.lumina_living = 0.15f;
            break;
        case 6: // Overcast: full cloud deck, sun behind it -> very soft shadows, flat cool light
            outdoor(38.0f, 0.1200f, 1.60f, 0.95f, 1.60f, 0.00110f, 0.94f, 0.20f, 0.03f);
            sky.cloud_altitude = 1.4f;
            break;
        case 3: // Night: moonlight key (moon opposite the sun), starry sky
            sky.dynamic_360_sky = true;
            sky.sun_hour = 22.5f;
            sky.sun_softness = 0.0060f;
            sky.atmo_dust = 1.0f;
            sky.cloud_coverage = 0.25f;
            sky.cloud_density = 0.8f;
            sky.fog_density = 0.00040f;
            sky.exposure = 1.02f;
            sky.auto_exposure = 0.30f;
            sky.bloom = 0.12f;
            break;
        case 4: // Studio: soft neutral dome for showcasing models (no atmosphere colours, no clouds)
            sky.dynamic_360_sky = false;
            sky.sun_hour = hour_for_sun_elevation(48.0f, sky.sun_tilt);
            sky.sun_intensity = 1.10f;
            sky.sun_color = {1.0f, 0.99f, 0.97f};
            sky.sky_zenith = {0.44f, 0.45f, 0.48f};
            sky.sky_horizon = {0.64f, 0.65f, 0.68f};
            sky.ground_color = {0.30f, 0.30f, 0.31f};
            sky.ambient = 0.88f;
            sky.sun_softness = 0.0800f;
            sky.atmo_dust = 1.0f;
            sky.cloud_coverage = 0.0f;
            sky.cloud_density = 1.0f;
            sky.fog_density = 0.0f;
            sky.exposure = 0.92f;
            sky.auto_exposure = 0.0f;
            sky.bloom = 0.04f;
            break;
        default: // 5 Neutral: material inspection - real sun size, neutral light, no grading / fog / clouds / auto exposure
            sky.preset_id = 5;
            sky.dynamic_360_sky = false;
            sky.sun_hour = hour_for_sun_elevation(45.0f, sky.sun_tilt);
            sky.sun_intensity = 3.20f;
            sky.sun_color = {1.0f, 1.0f, 1.0f};
            sky.sky_zenith = {0.20f, 0.36f, 0.70f};
            sky.sky_horizon = {0.55f, 0.66f, 0.80f};
            sky.ground_color = {0.30f, 0.30f, 0.30f};
            sky.ambient = 0.72f;
            sky.sun_softness = 0.00465f;
            sky.atmo_dust = 1.0f;
            sky.cloud_coverage = 0.0f;
            sky.cloud_density = 1.0f;
            sky.fog_density = 0.0f;
            sky.exposure = 0.88f;
            sky.auto_exposure = 0.0f;
            sky.bloom = 0.0f;
            sky.tonemap_mode = 2; // neutral tonemapper
            break;
        }
    }

    void ensure_limestone_paver_material(renderer::WorldRenderer& world, u32 res = 1024u, f32 seed = 1.0f) {
        if (limestone_paver_mat_.valid() && limestone_res_ == res && std::abs(limestone_seed_ - seed) < 1e-4f) {
            return;
        }
        limestone_res_ = res;
        limestone_seed_ = seed;
        const renderer::ProceduralPbrMaps maps = renderer::make_limestone_paver_maps({res, 3.6f, seed});
        renderer::PbrMaterial mat;
        mat.base_color = world.upload_texture(maps.albedo, /*srgb=*/true);
        mat.normal = world.upload_texture(maps.normal, /*srgb=*/false);
        mat.metallic_roughness = world.upload_texture(maps.metallic_roughness, /*srgb=*/false);
        mat.occlusion = world.upload_texture(maps.occlusion, /*srgb=*/false);
        mat.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f};
        mat.metallic = 0.0f;
        mat.roughness = 1.0f;
        mat.normal_scale = 1.0f;
        mat.occlusion_strength = 1.0f;
        if (!limestone_paver_mat_.valid()) {
            limestone_paver_mat_ = world.add_material(mat);
        } else {
            world.update_material(limestone_paver_mat_, mat);
        }
        if (limestone_paver_mat_.valid()) {
            auto& cm = mat_cpu_maps_cache_[limestone_paver_mat_.id];
            cm.name = "Limestone_Paver";
            cm.tex_rel = {"[Procedural] Limestone_Albedo", "[Procedural] Limestone_Normal",
                          "[Procedural] Limestone_Roughness", "", "[Procedural] Limestone_AO"};
            cm.tex_img = {maps.albedo, maps.normal, maps.metallic_roughness, {}, maps.occlusion};
        }
    }

    // 1-Click Pure Blank Empty Level (zero starter objects — drag & drop anything from scratch!)
    void load_empty_level(renderer::WorldRenderer& world) {
        exit_mesh_edit_mode();
        exit_cine_camera_pilot();
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = true;
        clay_scene = false;
        bm_scene_active_ = false;
        editor_mode = true;
        inspect_sky = false;
        inspect_camera = false;
        entities.clear();
        clear_fracture_placed();
        clear_undo_history();
        selected = -1;
        apply_horizon_look(world, false); // golden-hour horizon + glossy floor + glowing grid
        requested_cam_pos = {0.0f, 3.8f, 10.5f};
        requested_cam_yaw = math::radians(-90.0f);
        requested_cam_pitch = math::radians(-14.0f);
        camera_reset_requested = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast("Empty Level Ready — drag & drop Limestone Floor, Player Pawn, Lights, or press TAB to model!");
    }

    // ---- PITCH-BLACK EMPTY LEVEL (Total Darkness Void: 0 objects, 0 lights, 0 sky, 0 ambient, 0 HDRI!) ----
    void load_pitch_black_empty_level(renderer::WorldRenderer& world) {
        exit_mesh_edit_mode();
        exit_cine_camera_pilot();
        clear_terrain_runtimes();
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        rose_active_ = false;
        rose_prop_live_ = false;
        rose_mist_.drops.clear();
        rose_hdri_uploaded_mode_ = -1;
        hdri_studio_.active = false;
        world.clear_hdri_environment();

        blank_scene = true;
        clay_scene = false;
        bm_scene_active_ = false;
        editor_mode = true;
        inspect_sky = false;
        inspect_camera = false;
        entities.clear();
        clear_all_cloth_slots(world);
        clear_fracture_placed();
        clear_undo_history();
        selected = -1;

        // Absolute zero lighting: no sun, no moon, no stars, no clouds, no sky IBL, no ambient, no auto-exposure!
        sky.preset_id = 3;
        sky.dynamic_360_sky = false;
        sky.animate_day_cycle = false;
        sky.sun_intensity = 0.0f;
        sky.sun_color = {0.0f, 0.0f, 0.0f};
        sky.sky_zenith = {0.0f, 0.0f, 0.0f};
        sky.sky_horizon = {0.0f, 0.0f, 0.0f};
        sky.ground_color = {0.0f, 0.0f, 0.0f};
        sky.ambient = 0.0f;
        sky.sky_gain = 0.0f;
        sky.cloud_coverage = 0.0f;
        sky.fog_density = 0.0f;
        sky.bloom = 0.0f;
        sky.auto_exposure = 0.0f;
        sky.exposure = 1.0f;
        sky.hdri_path.clear();
        sky.hdri_intensity = 0.0f;
        sky.hdri_bg_brightness = 0.0f;

        requested_cam_pos = {0.0f, 2.2f, 7.5f};
        requested_cam_yaw = math::radians(-90.0f);
        requested_cam_pitch = math::radians(-10.0f);
        camera_reset_requested = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast("Empty Level (Pitch Black) — Total Darkness Void. Press Shift+A to add lights & objects.");
    }

    // ---- DEDICATED NOVA FRACTURE & DESTRUCTION TESTING ARENA (Jolt 5.2 — 5 Engineered Bays!) ----
    void load_fracture_arena_level(renderer::WorldRenderer& world) {
        exit_mesh_edit_mode();
        exit_cine_camera_pilot();
        if (physics_sim_in_editor_) stop_editor_physics_sim(world, false);
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = true;
        clay_scene = false;
        bm_scene_active_ = false;
        editor_mode = true;
        inspect_sky = false;
        inspect_camera = false;
        entities.clear();
        clear_fracture_placed();
        rigid_world_.clear();
        clear_undo_history();
        selected = -1;
        fracture_arena_active_ = true;

        apply_sky_preset(1); // Crisp Architectural Daylight for clear crack & debris visibility!

        // 1) 64m x 64m Architectural Concrete Testing Floor (y = 0)
        {
            renderer::PbrMaterial floor_m{};
            floor_m.base_color_factor = {0.42f, 0.44f, 0.46f, 1.0f};
            floor_m.roughness = 0.78f;
            floor_m.metallic = 0.0f;
            const renderer::MaterialId mat_floor = world.add_material(floor_m);

            renderer::MeshData md = renderer::make_cube(1.0f);
            for (auto& v : md.vertices) {
                v.position.x *= 64.0f;
                v.position.y *= 0.40f;
                v.position.z *= 64.0f;
                v.color = {1.0f, 1.0f, 1.0f, 12.0f};
            }
            CraftEntity fl{};
            fl.name = "Arena_Concrete_Floor";
            fl.mesh = world.upload(md);
            fl.material = mat_floor;
            fl.position = {0.0f, -0.20f, 0.0f};
            fl.scale = {1.0f, 1.0f, 1.0f};
            fl.half_extents = {32.0f, 0.20f, 32.0f};
            fl.has_collider = true;
            fl.phys.body_type = physics::BodyType::Static;
            fl.phys.shape = physics::ShapeType::Box;
            fl.phys.material = physics::PhysicsMaterialPreset::Concrete;
            entities.push_back(std::move(fl));
        }

        // Helper for static architectural concrete / steel frames
        renderer::PbrMaterial frame_conc_m{};
        frame_conc_m.base_color_factor = {0.56f, 0.59f, 0.62f, 1.0f};
        frame_conc_m.roughness = 0.82f;
        const renderer::MaterialId mat_frame_conc = world.add_material(frame_conc_m);

        renderer::PbrMaterial frame_steel_m{};
        frame_steel_m.base_color_factor = {0.18f, 0.20f, 0.24f, 1.0f};
        frame_steel_m.roughness = 0.35f;
        frame_steel_m.metallic = 0.85f;
        const renderer::MaterialId mat_frame_steel = world.add_material(frame_steel_m);

        auto add_static_box = [&](std::string name, renderer::MaterialId mat, const Vec3& center, const Vec3& size) {
            renderer::MeshData md = renderer::make_cube(1.0f);
            for (auto& v : md.vertices) {
                v.position.x *= size.x;
                v.position.y *= size.y;
                v.position.z *= size.z;
                v.color = {1.0f, 1.0f, 1.0f, 12.0f};
            }
            CraftEntity e{};
            e.name = std::move(name);
            e.mesh = world.upload(md);
            e.material = mat;
            e.position = center;
            e.scale = {1.0f, 1.0f, 1.0f};
            e.half_extents = size * 0.5f;
            e.has_collider = true;
            e.phys.body_type = physics::BodyType::Static;
            e.phys.shape = physics::ShapeType::Box;
            e.phys.material = physics::PhysicsMaterialPreset::Concrete;
            entities.push_back(std::move(e));
        };

        // ---- BAY 1 (Far Left): UNIFORM CONCRETE WALL (48 Voronoi Cells) ----
        bake_fracture_wall_custom(world, "Bay1_Concrete", physics::FracturePattern::Uniform,
                                  physics::FractureMaterialPreset::Concrete, {1.65f, 1.35f, 0.16f}, 48u,
                                  {-11.2f, 0.0f, 0.2f}, 0.0f, true);

        // ---- BAY 2 (Mid Left): INTERLOCKED BRICK MASONRY WALL (Stretcher Bond + Gravity Cascade) ----
        bake_fracture_wall_custom(world, "Bay2_Brick", physics::FracturePattern::Brick,
                                  physics::FractureMaterialPreset::Brick, {1.65f, 1.35f, 0.16f}, 60u,
                                  {-5.8f, 0.0f, -1.6f}, 0.0f, true);

        // ---- BAY 3 (Center Hero): 2-STORY CONCRETE STRUCTURAL FRAME + CLUSTERED FRACTURE INFILL ----
        {
            constexpr f32 kColW = 0.40f;
            constexpr f32 kBayW = 2.90f;
            constexpr f32 kFloorH = 2.55f;
            constexpr f32 kSlabH = 0.30f;
            constexpr f32 kDepth = 2.80f;
            const Vec3 org{0.0f, 0.0f, -2.4f};
            const f32 total_w = kBayW + kColW * 2.0f + 0.10f;
            for (int s = 0; s < 3; ++s) {
                const f32 sy = kSlabH * 0.5f + static_cast<f32>(s) * (kFloorH + kSlabH);
                add_static_box(std::format("Bay3_Slab_{}", s), mat_frame_conc, {org.x, sy, org.z}, {total_w, kSlabH, kDepth + kColW});
            }
            const f32 col_h = 2.0f * (kFloorH + kSlabH);
            const f32 xs[2] = {org.x - (kBayW + kColW) * 0.5f, org.x + (kBayW + kColW) * 0.5f};
            const f32 zs[2] = {org.z - kDepth * 0.5f, org.z + kDepth * 0.5f};
            for (int ci = 0; ci < 2; ++ci) {
                for (int zi = 0; zi < 2; ++zi) {
                    add_static_box(std::format("Bay3_Col_{}_{}", ci, zi), mat_frame_conc, {xs[ci], col_h * 0.5f, zs[zi]}, {kColW, col_h, kColW});
                }
            }
            // Ground floor & 2nd floor Clustered Fracture Infill panels inside the concrete frame!
            const f32 front_z = org.z + kDepth * 0.5f;
            bake_fracture_wall_custom(world, "Bay3_Infill_F1", physics::FracturePattern::Clustered,
                                      physics::FractureMaterialPreset::Concrete, {kBayW * 0.49f, kFloorH * 0.49f, 0.14f}, 42u,
                                      {org.x, kSlabH, front_z}, kSlabH, true);
            bake_fracture_wall_custom(world, "Bay3_Infill_F2", physics::FracturePattern::Clustered,
                                      physics::FractureMaterialPreset::Concrete, {kBayW * 0.49f, kFloorH * 0.49f, 0.14f}, 42u,
                                      {org.x, kSlabH * 2.0f + kFloorH, front_z}, kSlabH * 2.0f + kFloorH, true);
        }

        // ---- BAY 4 (Mid Right): TEMPERED GLASS PANE IN STEEL FRAME (Radial Spiderweb Fracture) ----
        {
            const Vec3 gp{5.8f, 0.0f, -1.6f};
            add_static_box("Bay4_GlassFrame_L", mat_frame_steel, {gp.x - 1.56f, 1.32f, gp.z}, {0.10f, 2.64f, 0.16f});
            add_static_box("Bay4_GlassFrame_R", mat_frame_steel, {gp.x + 1.56f, 1.32f, gp.z}, {0.10f, 2.64f, 0.16f});
            add_static_box("Bay4_GlassFrame_T", mat_frame_steel, {gp.x, 2.60f, gp.z}, {3.22f, 0.10f, 0.16f});
            bake_fracture_wall_custom(world, "Bay4_Glass", physics::FracturePattern::Radial,
                                      physics::FractureMaterialPreset::Glass, {1.50f, 1.25f, 0.04f}, 48u,
                                      gp, 0.0f, true);
        }

        // ---- BAY 5 (Far Right): TIMBER WOOD WALL (Grain-Aligned Splinter Fracture) ----
        bake_fracture_wall_custom(world, "Bay5_Wood", physics::FracturePattern::Splinter,
                                  physics::FractureMaterialPreset::Wood, {1.55f, 1.30f, 0.09f}, 48u,
                                  {11.2f, 0.0f, 0.2f}, 0.0f, true);

        // ---- BAY 6 (HERO BACK-CENTER): HOUDINI 4-STORY CONCRETE DEMOLITION TOWER (Window Cutouts + Progressive Collapse!) ----
        spawn_houdini_demolition_tower(world, {0.0f, 0.0f, -10.8f}, /*silent=*/true);

        // ---- PLAYER SPAWN POINT (facing all 5 Destruction Bays + 4-Story Houdini Tower!) ----
        {
            CraftEntity pawn{};
            pawn.name = "Arena_PlayerSpawn";
            pawn.kind = EntityKind::PlayerPawn;
            pawn.position = {0.0f, 0.0f, 13.5f};
            pawn.rotation_deg = {0.0f, 0.0f, 0.0f};
            pawn.scale = {1.0f, 1.0f, 1.0f};
            pawn.half_extents = {0.35f, 0.90f, 0.35f};
            pawn.local_center = {0.0f, 0.90f, 0.0f};
            pawn.has_collider = false;
            pawn.pawn->active_spawn = true;
            pawn.pawn->third_person = false;
            entities.push_back(std::move(pawn));
        }

        physics_world_dirty_ = true;
        scene_dirty = false;
        requested_cam_pos = {0.0f, 6.2f, 18.8f};
        const Vec3 look_dir = math::normalize(Vec3{0.0f, 3.2f, -3.5f} - requested_cam_pos);
        requested_cam_yaw = std::atan2(look_dir.z, look_dir.x);
        requested_cam_pitch = std::asin(std::clamp(look_dir.y, -0.98f, 0.98f));
        camera_reset_requested = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast("HOUDINI FRACTURE ARENA READY (5 Bays + 4-Story Concrete Tower + Micro-Debris + Volumetric Dust)! Press [F5] PLAY!");
    }

    // Exact 1:1 Vulkan RT Port of the Procedural Limestone Paver Floor (Night + Warm Amber Lamp + 2048px Seamless PBR!)
    void load_limestone_floor_scene(renderer::WorldRenderer& world, u32 res = 2048u) {
        exit_mesh_edit_mode();
        exit_cine_camera_pilot();
        ensure_limestone_paver_material(world, res, limestone_seed_);
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = true;
        clay_scene = false;
        bm_scene_active_ = false;
        editor_mode = true;
        inspect_sky = false;
        inspect_camera = false;
        entities.clear();
        clear_undo_history();
        selected = -1;

        // Single committed night look: deep warm-black night sky (#0b0907), warm amber night fog, zero daytime sun/clouds
        sky.preset_id = 3;
        sky.sun_hour = 21.5f;
        sky.sun_intensity = 0.0f;
        sky.sun_color = {1.00f, 0.72f, 0.46f};
        sky.sky_zenith = {0.003f, 0.004f, 0.007f};
        sky.sky_horizon = {0.012f, 0.009f, 0.007f};
        sky.ground_color = {0.005f, 0.004f, 0.003f};
        sky.ambient = 0.14f;
        sky.sky_gain = 1.00f;
        sky.fog_density = 0.028f;
        sky.exposure = 1.12f;
        sky.bloom = 0.16f;
        sky.saturation = 1.06f;
        sky.auto_exposure = 0.0f;
        sky.lumina_living = 0.0f;
        sky.temperature = 0.0f;
        sky.tint = 0.0f;
        sky.contrast = 1.0f;
        sky.shadow_lift = 0.0f;
        sky.tonemap_mode = 3; // NOVA Look

        // 1. 72m x 72m Seamless Procedural Limestone Paver Floor (20x20 tiles of 3.6m = 8x4 slabs of 0.9x0.45m!)
        {
            CraftEntity fl;
            fl.name = "Limestone_Paver_Floor";
            fl.kind = EntityKind::Plane;
            fl.mesh = m_limestone_floor_;
            fl.material = limestone_paver_mat_;
            fl.position = {0.0f, 0.0f, 0.0f};
            fl.scale = {1.0f, 1.0f, 1.0f};
            fl.local_center = {0.0f, 0.02f, 0.0f};
            fl.half_extents = {36.0f, 0.06f, 36.0f};
            fl.pom_depth = 0.0f; // Pure high-res normal + AO + roughness keeps 3.5mm joints & pits 100% razor-sharp!
            fl.world_lock_uv = false; // Exact 20x20 UVs baked into m_limestone_floor_ for 3.6m physical tiles!
            fl.casts_shadow = false;
            fl.has_collider = false;
            entities.push_back(std::move(fl));
        }
        // 2. Warm Amber Night Lamp (exact 8 deg azimuth, distance 5.5m, height 2.2m, #ffb877, power 150!)
        {
            const f32 az = math::radians(8.0f);
            CraftEntity lamp;
            lamp.name = "Warm_Amber_Lamp";
            lamp.kind = EntityKind::PointLight;
            lamp.mesh = m_light_;
            lamp.material = {};
            lamp.position = {std::sin(az) * 5.5f, 2.2f, -std::cos(az) * 5.5f};
            lamp.scale = {1.0f, 1.0f, 1.0f};
            lamp.local_center = {0.0f, 0.0f, 0.0f};
            lamp.half_extents = {0.35f, 0.35f, 0.35f};
            lamp.light->type = renderer::LightType::Point;
            lamp.light->color = {1.00f, 0.722f, 0.467f}; // exact #ffb877
            lamp.light->intensity = 150.0f;
            lamp.light->range = 42.0f;
            lamp.light->radius = 0.14f;
            lamp.light->shadows = true;
            lamp.casts_shadow = false;
            lamp.has_collider = false;
            lamp.pom_depth = 0.0f;
            entities.push_back(std::move(lamp));
        }
        // 3. Optional PBR Test Sphere (0.45m radius at (0, 0.45, -1.4); toggle visibility [H] in Outliner!)
        {
            CraftEntity sp;
            sp.name = "Limestone_Test_Sphere";
            sp.kind = EntityKind::Mesh;
            sp.mesh = m_test_sphere_;
            sp.material = limestone_paver_mat_;
            sp.position = {0.0f, 0.45f, -1.4f};
            sp.scale = {1.0f, 1.0f, 1.0f};
            sp.local_center = {0.0f, 0.0f, 0.0f};
            sp.half_extents = {0.45f, 0.45f, 0.45f};
            sp.pom_depth = 0.0f;
            sp.world_lock_uv = false;
            sp.casts_shadow = true;
            sp.has_collider = true;
            sp.visible = false; // matches HTML checkbox default (unchecked); press H to reveal!
            entities.push_back(std::move(sp));
        }

        selected = 1; // Select the Warm Amber Lamp so user can adjust power/position immediately!
        // Exact HTML camera pose: HOME_POS = (0, 1.15, 2.4) looking at HOME_TGT = (0, 0, -2.6)
        requested_cam_pos = {0.0f, 1.15f, 2.4f};
        const Vec3 dir = math::normalize(Vec3{0.0f, 0.0f, -2.6f} - requested_cam_pos);
        requested_cam_yaw = std::atan2(dir.z, dir.x);
        requested_cam_pitch = std::asin(std::clamp(dir.y, -0.98f, 0.98f));
        camera_reset_requested = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast(std::format("Loaded Limestone Paver Floor ({}px Seamless PBR + Warm Amber RT Lamp)!", res));
    }

    // NOVA PRISM — 4K High-Detail Shader & Lighting Benchmark Pavilion
    // Showcases Chrome, 4K Brushed Iron, 4K Hammered Gold/Copper, Glossy Car Paint/Plastic, Matte Clay,
    // Optical Glass/Liquid, Live Animated Water Pool, Cornell GI Color-Bleed Alcove, IES Spotlights & Neon!
    void load_shader_benchmark_scene(renderer::WorldRenderer& world) {
        exit_mesh_edit_mode();
        exit_cine_camera_pilot();
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = true;
        clay_scene = false;
        bm_scene_active_ = true;
        inspect_sky = false;
        inspect_camera = false;
        entities.clear();
        clear_undo_history();
        selected = -1;
        ensure_vfs_initialized();

        // Bake 4K-grade procedural PBR maps + load real user PBR floor textures once, uploaded in ONE DMA ring batch
        // AND materialize ALL Models (.glb), Materials (.nova.mat.json), and Textures (.png) into Assets/ so NOTHING is hidden!
        if (!bm_ready_) {
            const auto iron_tex   = benchmark::bake_4k_brushed_iron(1024u);
            const auto gold_tex   = benchmark::bake_4k_hammered_metal(1024u, {1.00f, 0.78f, 0.34f}, 0.14f, 307u);
            const auto copper_tex = benchmark::bake_4k_hammered_metal(1024u, {0.95f, 0.56f, 0.40f}, 0.19f, 409u);
            const auto wall_tex   = benchmark::bake_4k_fluted_concrete(1024u);

            // Load real high-res PBR floor maps (albedo, OpenGL normal, roughness, AO) if staged in assets/textures/benchmark_floor
            benchmark::PbrTextureSet stone_tex;
            bool loaded_real_floor = false;
            for (const std::filesystem::path& dir : {
                     std::filesystem::path("assets/textures/benchmark_floor"),
                     std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "textures/benchmark_floor"}) {
                renderer::ImageData alb, nrm, rgh, ao;
                if (renderer::load_image_file((dir / "albedo.jpg").string(), alb) &&
                    renderer::load_image_file((dir / "normal.jpg").string(), nrm) &&
                    renderer::load_image_file((dir / "roughness.jpg").string(), rgh) &&
                    renderer::load_image_file((dir / "ao.jpg").string(), ao)) {
                    stone_tex.albedo = std::move(alb);
                    stone_tex.normal = std::move(nrm);
                    stone_tex.mr.width = rgh.width;
                    stone_tex.mr.height = rgh.height;
                    stone_tex.mr.rgba.resize(rgh.rgba.size(), 255u);
                    for (usize i = 0; i + 3 < rgh.rgba.size(); i += 4) {
                        stone_tex.mr.rgba[i + 0] = 0u;
                        stone_tex.mr.rgba[i + 1] = rgh.rgba[i + 0];
                        stone_tex.mr.rgba[i + 2] = 0u;
                        stone_tex.mr.rgba[i + 3] = 255u;
                    }
                    stone_tex.ao = std::move(ao);
                    loaded_real_floor = true;
                    NOVA_INFO("Studio", "Benchmark floor: loaded real PBR maps ({}x{}) from {}",
                              stone_tex.albedo.width, stone_tex.albedo.height, dir.string());
                    break;
                }
            }
            if (!loaded_real_floor) {
                stone_tex = benchmark::bake_4k_gallery_stone(2048u);
            }

            const renderer::MeshData sphere_md = benchmark::make_hero_sphere(0.62f, 64, 48);
            const renderer::MeshData cube_md   = renderer::make_cube(1.0f);
            const renderer::MeshData water_md  = benchmark::make_water_pool_mesh(6.8f, 4.2f, 64, 40);
            const renderer::MeshData bottle_md = make_bottle_shell();
            const renderer::MeshData cup_md    = make_drinking_cup();

            world.begin_upload_batch();
            auto upload_pbr = [&](const benchmark::PbrTextureSet& ts, f32 metallic, f32 roughness, std::string cname) {
                renderer::PbrMaterial m;
                m.base_color = world.upload_texture(ts.albedo, true);
                m.normal = world.upload_texture(ts.normal, false);
                m.metallic_roughness = world.upload_texture(ts.mr, false);
                m.occlusion = world.upload_texture(ts.ao, false);
                m.metallic = metallic;
                m.roughness = roughness;
                const renderer::MaterialId id = world.add_material(m);
                if (id.valid()) {
                    auto& cm = mat_cpu_maps_cache_[id.id];
                    cm.name = std::move(cname);
                    cm.tex_img = {ts.albedo, ts.normal, ts.mr, ts.mr, ts.ao};
                    cm.tex_rel = {"[Benchmark] Albedo", "[Benchmark] Normal", "[Benchmark] Roughness",
                                  "[Benchmark] Metallic", "[Benchmark] AO"};
                }
                return id;
            };
            bm_floor_mat_  = upload_pbr(stone_tex, 0.0f, loaded_real_floor ? 0.56f : 1.0f, "Benchmark_Floor");
            bm_iron_mat_   = upload_pbr(iron_tex, 1.0f, 1.0f, "Brushed_Iron");
            bm_gold_mat_   = upload_pbr(gold_tex, 1.0f, 1.0f, "Hammered_Gold");
            bm_copper_mat_ = upload_pbr(copper_tex, 1.0f, 1.0f, "Hammered_Copper");
            bm_wall_mat_   = upload_pbr(wall_tex, 0.0f, 1.0f, "Fluted_Concrete");

            auto solid_mat = [&](Vec3 col, f32 met, f32 rough, Vec3 emissive = {0, 0, 0}) {
                renderer::PbrMaterial m;
                m.base_color_factor = {col.x, col.y, col.z, 1.0f};
                m.metallic = met;
                m.roughness = rough;
                m.emissive_factor = emissive;
                return world.add_material(m);
            };
            bm_chrome_mat_       = solid_mat({0.96f, 0.97f, 0.99f}, 1.0f, 0.025f);
            bm_red_lacquer_mat_  = solid_mat({0.78f, 0.04f, 0.04f}, 0.0f, 0.055f);
            bm_blue_polymer_mat_ = solid_mat({0.04f, 0.24f, 0.85f}, 0.0f, 0.10f);
            bm_matte_clay_mat_   = solid_mat({0.86f, 0.84f, 0.80f}, 0.0f, 0.86f);
            bm_dark_plinth_mat_  = solid_mat({0.36f, 0.35f, 0.33f}, 0.22f, 0.22f);
            bm_pool_basin_mat_   = solid_mat({0.075f, 0.135f, 0.155f}, 0.0f, 0.48f);
            bm_beam_mat_         = solid_mat({0.06f, 0.065f, 0.075f}, 0.88f, 0.16f);
            bm_glow_orb_mat_     = solid_mat({1.00f, 0.96f, 0.88f}, 0.0f, 0.12f, {14.0f, 12.0f, 9.2f});
            bm_cornell_red_mat_  = solid_mat({0.78f, 0.08f, 0.07f}, 0.0f, 0.85f);
            bm_cornell_blue_mat_ = solid_mat({0.08f, 0.26f, 0.82f}, 0.0f, 0.85f);
            bm_neon_amber_mat_   = solid_mat({1.00f, 0.68f, 0.26f}, 0.0f, 0.20f, {16.0f, 8.2f, 2.2f});
            bm_neon_cyan_mat_    = solid_mat({0.25f, 0.88f, 1.00f}, 0.0f, 0.20f, {1.8f, 9.5f, 14.0f});

            // Also register Optical Crystal Glass PBR material for applying onto any arbitrary 3D model!
            renderer::PbrMaterial glass_pbr{};
            glass_pbr.base_color_factor = {0.96f, 0.98f, 1.00f, 0.16f};
            glass_pbr.metallic = 0.0f;
            glass_pbr.roughness = 0.02f;
            glass_pbr.transmission_factor = 0.95f;
            glass_pbr.ior = 1.52f;
            glass_pbr.alpha_blend = true;
            const renderer::MaterialId bm_glass_mat = world.add_material(glass_pbr);

            bm_sphere_    = world.upload(sphere_md);
            bm_cube_      = world.upload(cube_md);
            bm_water_     = world.upload(water_md);
            bm_bottle_    = world.upload(bottle_md);
            bm_cup_       = world.upload(cup_md);
            world.end_upload_batch();

            // ---- UNIFIED ASSET-FIRST DOCTRINE: Materialize Models (.glb), Textures (.png) & Materials (.nova.mat.json) into Assets/!
            {
                std::error_code ec;
                const auto vroot = asset_vfs_.root();
                const auto mod_dir = vroot / "Models";
                const auto mat_dir = vroot / "Materials";
                const auto tex_dir = vroot / "Textures" / "Starter";
                std::filesystem::create_directories(mod_dir, ec);
                std::filesystem::create_directories(mat_dir, ec);
                std::filesystem::create_directories(tex_dir, ec);

                auto ensure_glb = [&](const char* filename, const renderer::MeshData& md, const renderer::GlbExportMaterial& gm, const char* mname) {
                    const auto p = mod_dir / filename;
                    if (!std::filesystem::exists(p, ec)) {
                        (void)renderer::save_mesh_glb(p, md, gm, mname);
                    }
                };
                const renderer::GlbExportMaterial glass_gm{"Optical_Crystal_Glass", {0.96f, 0.98f, 1.0f, 0.18f}, 0.0f, 0.02f, 0.95f, 1.52f, false};
                const renderer::GlbExportMaterial clay_gm{"Matte_Ceramic_Clay", {0.86f, 0.84f, 0.80f, 1.0f}, 0.0f, 0.86f, 0.0f, 1.50f, false};
                const renderer::GlbExportMaterial water_gm{"Aqua_Water_Surface", {0.03f, 0.24f, 0.28f, 0.65f}, 0.0f, 0.03f, 0.85f, 1.333f, true};
                ensure_glb("Crystal_Bottle.glb",    bottle_md, glass_gm, "Crystal_Bottle");
                ensure_glb("Crystal_Tumbler.glb",   cup_md,    glass_gm, "Crystal_Tumbler");
                ensure_glb("Shader_Sphere.glb",     sphere_md, clay_gm,  "Shader_Sphere");
                ensure_glb("Arch_Block.glb",        cube_md,   clay_gm,  "Arch_Block");
                ensure_glb("Water_Basin_Plane.glb", water_md,  water_gm, "Water_Basin_Plane");

                // Helper to downscale 1024/2048 baked map to fast 512x512 PNG for Content Browser & Material Graph inspection
                auto save_tex_512 = [&](const std::string& base_stem, const benchmark::PbrTextureSet& ts) {
                    auto down_to_512 = [](const renderer::ImageData& src) -> renderer::ImageData {
                        if (src.width <= 512u && src.height <= 512u) return src;
                        renderer::ImageData out;
                        out.width = 512u;
                        out.height = 512u;
                        out.rgba.resize(512u * 512u * 4u);
                        for (u32 y = 0; y < 512u; ++y) {
                            const u32 sy = (y * src.height) / 512u;
                            for (u32 x = 0; x < 512u; ++x) {
                                const u32 sx = (x * src.width) / 512u;
                                const usize si = (static_cast<usize>(sy) * src.width + sx) * 4u;
                                const usize di = (static_cast<usize>(y) * 512u + x) * 4u;
                                std::memcpy(&out.rgba[di], &src.rgba[si], 4u);
                            }
                        }
                        return out;
                    };
                    const auto p_alb = tex_dir / (base_stem + "_albedo.png");
                    const auto p_nrm = tex_dir / (base_stem + "_normal.png");
                    const auto p_mr  = tex_dir / (base_stem + "_mr.png");
                    const auto p_ao  = tex_dir / (base_stem + "_ao.png");
                    if (!std::filesystem::exists(p_alb, ec)) (void)renderer::save_image_png(p_alb, down_to_512(ts.albedo));
                    if (!std::filesystem::exists(p_nrm, ec)) (void)renderer::save_image_png(p_nrm, down_to_512(ts.normal));
                    if (!std::filesystem::exists(p_mr,  ec)) (void)renderer::save_image_png(p_mr,  down_to_512(ts.mr));
                    if (!std::filesystem::exists(p_ao,  ec)) (void)renderer::save_image_png(p_ao,  down_to_512(ts.ao));
                };
                save_tex_512("Brushed_Iron",       iron_tex);
                save_tex_512("Hammered_Gold",      gold_tex);
                save_tex_512("Hammered_Copper",    copper_tex);
                save_tex_512("Fluted_Concrete",    wall_tex);
                save_tex_512("Gallery_Travertine", stone_tex);

                auto register_mat = [&](const std::string& name, renderer::MaterialId mid,
                                        Vec3 alb, f32 met, f32 rgh, f32 pom = 0.0f,
                                        const std::string& tex_stem = {},
                                        Vec3 em = {0, 0, 0}, f32 trans = 0.0f, f32 ior = 1.50f) {
                    const std::string rel = "Materials/" + name + ".nova.mat.json";
                    material_asset_cache_[rel] = mid;
                    const auto p = mat_dir / (name + ".nova.mat.json");
                    if (!std::filesystem::exists(p, ec)) {
                        const std::string t_alb = tex_stem.empty() ? "" : ("Textures/Starter/" + tex_stem + "_albedo.png");
                        const std::string t_nrm = tex_stem.empty() ? "" : ("Textures/Starter/" + tex_stem + "_normal.png");
                        const std::string t_mr  = tex_stem.empty() ? "" : ("Textures/Starter/" + tex_stem + "_mr.png");
                        const std::string t_ao  = tex_stem.empty() ? "" : ("Textures/Starter/" + tex_stem + "_ao.png");
                        std::ofstream mf(p, std::ios::binary | std::ios::trunc);
                        if (mf) {
                            mf << std::format(
                                "{{\n"
                                "  \"name\": \"{}\",\n"
                                "  \"albedo\": [{:.4f}, {:.4f}, {:.4f}, 1.0],\n"
                                "  \"metallic\": {:.4f},\n"
                                "  \"roughness\": {:.4f},\n"
                                "  \"normal_scale\": 1.0,\n"
                                "  \"ao_strength\": 1.0,\n"
                                "  \"pom_depth\": {:.4f},\n"
                                "  \"uv_tile\": 1.0,\n"
                                "  \"transmission\": {:.4f},\n"
                                "  \"ior\": {:.4f},\n"
                                "  \"emissive\": [{:.4f}, {:.4f}, {:.4f}],\n"
                                "  \"textures\": {{\n"
                                "    \"albedo\": \"{}\",\n"
                                "    \"normal\": \"{}\",\n"
                                "    \"roughness\": \"{}\",\n"
                                "    \"metallic\": \"{}\",\n"
                                "    \"ao\": \"{}\"\n"
                                "  }}\n"
                                "}}\n",
                                name, alb.x, alb.y, alb.z, met, rgh, pom, trans, ior,
                                em.x, em.y, em.z, t_alb, t_nrm, t_mr, t_mr, t_ao);
                        }
                    }
                };

                register_mat("Mirror_Chrome",         bm_chrome_mat_,       {0.96f, 0.97f, 0.99f}, 1.0f, 0.025f);
                register_mat("Brushed_Iron",          bm_iron_mat_,         {0.78f, 0.80f, 0.82f}, 1.0f, 0.28f, 0.0f, "Brushed_Iron");
                register_mat("Hammered_Gold",         bm_gold_mat_,         {1.00f, 0.78f, 0.34f}, 1.0f, 0.16f, 0.0f, "Hammered_Gold");
                register_mat("Hammered_Copper",       bm_copper_mat_,       {0.95f, 0.56f, 0.40f}, 1.0f, 0.20f, 0.0f, "Hammered_Copper");
                register_mat("Cherry_CarPaint",       bm_red_lacquer_mat_,  {0.78f, 0.04f, 0.04f}, 0.0f, 0.055f);
                register_mat("Cobalt_Polymer",        bm_blue_polymer_mat_, {0.04f, 0.24f, 0.85f}, 0.0f, 0.10f);
                register_mat("Matte_Ceramic_Clay",    bm_matte_clay_mat_,   {0.86f, 0.84f, 0.80f}, 0.0f, 0.86f);
                register_mat("Optical_Crystal_Glass", bm_glass_mat,         {0.96f, 0.98f, 1.00f}, 0.0f, 0.02f, 0.0f, "", {0,0,0}, 0.95f, 1.52f);
                register_mat("Gallery_Travertine",    bm_floor_mat_,        {0.76f, 0.75f, 0.72f}, 0.0f, loaded_real_floor ? 0.56f : 0.32f, 0.014f, "Gallery_Travertine");
                register_mat("Fluted_Concrete",       bm_wall_mat_,         {0.80f, 0.78f, 0.74f}, 0.0f, 0.78f, 0.018f, "Fluted_Concrete");
                register_mat("Dark_Titanium_Plinth",  bm_dark_plinth_mat_,  {0.36f, 0.35f, 0.33f}, 0.22f, 0.22f);
                register_mat("Pool_Slate_Basin",      bm_pool_basin_mat_,   {0.075f, 0.135f, 0.155f}, 0.0f, 0.48f);
                register_mat("Anodized_Beam",         bm_beam_mat_,         {0.06f, 0.065f, 0.075f}, 0.88f, 0.16f);
                register_mat("Cornell_Crimson",       bm_cornell_red_mat_,  {0.78f, 0.08f, 0.07f}, 0.0f, 0.85f);
                register_mat("Cornell_Cobalt",        bm_cornell_blue_mat_, {0.08f, 0.26f, 0.82f}, 0.0f, 0.85f);
                register_mat("Warm_Glow_Emissive",    bm_glow_orb_mat_,     {1.00f, 0.96f, 0.88f}, 0.0f, 0.12f, 0.0f, "", {14.0f, 12.0f, 9.2f});
                register_mat("Neon_Amber_Emissive",   bm_neon_amber_mat_,   {1.00f, 0.68f, 0.26f}, 0.0f, 0.20f, 0.0f, "", {16.0f, 8.2f, 2.2f});
                register_mat("Neon_Cyan_Emissive",    bm_neon_cyan_mat_,    {0.25f, 0.88f, 1.00f}, 0.0f, 0.20f, 0.0f, "", {1.8f, 9.5f, 14.0f});

                mat_palette_ = {
                    {"CHROME",  bm_chrome_mat_},
                    {"IRON",    bm_iron_mat_},
                    {"GOLD",    bm_gold_mat_},
                    {"COPPER",  bm_copper_mat_},
                    {"CAR_RED", bm_red_lacquer_mat_},
                    {"POLYMER", bm_blue_polymer_mat_},
                    {"CLAY",    bm_matte_clay_mat_},
                    {"GLASS",   bm_glass_mat},
                    {"STONE",   bm_floor_mat_},
                    {"CONCRETE",bm_wall_mat_},
                };
            }
            bm_ready_ = true;
        }

        // Unified Pure AgX Physical Daylight (zero hardcoded oversaturation or forced ACES override!)
        sky.preset_id = 1;
        sky.sun_hour = 15.85f;
        sky.sun_intensity = 3.15f;
        sky.sun_softness = 0.032f;
        sky.sun_color = {1.00f, 0.95f, 0.88f};
        sky.sky_zenith = {0.10f, 0.29f, 0.74f};
        sky.sky_horizon = {0.46f, 0.66f, 0.90f};
        sky.ground_color = {0.30f, 0.29f, 0.28f};
        sky.ambient = 0.72f;
        sky.sky_gain = 1.12f;
        sky.fog_density = 0.00035f;
        sky.exposure = 0.76f;
        sky.bloom = 0.06f;
        sky.saturation = 1.00f;
        sky.lumina_living = 0.00f;
        sky.contrast = 1.00f;
        sky.shadow_lift = 0.00f;
        sky.tonemap_mode = 3; // NOVA Look (AgX + signature grade)

        auto mat_path_for = [&](renderer::MaterialId mid) -> std::string {
            for (const auto& kv : material_asset_cache_) {
                if (kv.second.id == mid.id) return kv.first;
            }
            return {};
        };

        auto add_box = [&](std::string name, Vec3 pos, Vec3 scale, renderer::MaterialId mat,
                           Vec2 uv = {1.0f, 1.0f}, f32 pom = 0.0f, bool world_uv = true) {
            CraftEntity e;
            e.name = std::move(name);
            e.kind = EntityKind::Mesh;
            e.mesh = bm_cube_;
            e.material = mat;
            e.source_path = "Models/Arch_Block.glb";
            e.material_path = mat_path_for(mat);
            e.position = pos;
            e.scale = scale;
            e.local_center = {0, 0, 0};
            e.half_extents = {0.5f, 0.5f, 0.5f};
            e.uv_tile = uv;
            e.pom_depth = pom;
            e.world_lock_uv = world_uv;
            e.casts_shadow = true;
            e.has_collider = true;
            entities.push_back(std::move(e));
        };

        // 1. 4K Travertine-Basalt Gallery Floor framing a REAL 0.68m Deep Recessed Crystal Water Pool Basin!
        // world_lock_uv = false + exact seamless 4.2m tile period (matching the 4.2m pool Z width) restores 100% razor-sharp 4K stone tiles!
        add_box("Gallery_Floor_North", {  0.0f, -0.04f, -10.00f}, {36.8f, 0.08f, 12.6f}, bm_floor_mat_, {8.7619f, 3.0f}, 0.014f, false);
        add_box("Gallery_Floor_South", {  0.0f, -0.04f,   6.80f}, {36.8f, 0.08f, 12.6f}, bm_floor_mat_, {8.7619f, 3.0f}, 0.014f, false);
        add_box("Gallery_Floor_West",  {-10.9f, -0.04f,  -1.60f}, {15.0f, 0.08f,  4.2f}, bm_floor_mat_, {3.5714f, 1.0f}, 0.014f, false);
        add_box("Gallery_Floor_East",  { 10.9f, -0.04f,  -1.60f}, {15.0f, 0.08f,  4.2f}, bm_floor_mat_, {3.5714f, 1.0f}, 0.014f, false);
        entities.back().uv_offset = {0.1905f, 0.0f}; // exact sub-millimeter grout alignment with North & South slabs!

        // 2. Recessed 0.68m Deep AAA Crystal Swimming Pool Basin + Live Optical Water Surface + Steel Coping Trim!
        {
            // Submerged deep dark slate-teal pool basin floor (at y = -0.62m) & inner basin walls
            add_box("Pool_Basin_Floor",  { 0.0f, -0.66f, -1.60f}, {7.2f, 0.08f, 4.6f}, bm_pool_basin_mat_, {1.0f, 1.0f}, 0.0f, false);
            add_box("Pool_Basin_Wall_N", { 0.0f, -0.32f, -3.76f}, {7.0f, 0.68f, 0.14f}, bm_pool_basin_mat_, {1.0f, 1.0f}, 0.0f, false);
            add_box("Pool_Basin_Wall_S", { 0.0f, -0.32f,  0.56f}, {7.0f, 0.68f, 0.14f}, bm_pool_basin_mat_, {1.0f, 1.0f}, 0.0f, false);
            add_box("Pool_Basin_Wall_W", {-3.46f, -0.32f, -1.60f}, {0.14f, 0.68f, 4.4f}, bm_pool_basin_mat_, {1.0f, 1.0f}, 0.0f, false);
            add_box("Pool_Basin_Wall_E", { 3.46f, -0.32f, -1.60f}, {0.14f, 0.68f, 4.4f}, bm_pool_basin_mat_, {1.0f, 1.0f}, 0.0f, false);

            // Calibrate crystal-pure swimming pool physical optics (Pope & Fry pure water, near-zero turbidity)
            water_settings.wave_height = 0.014f;
            water_settings.wavelength = 2.6f;
            water_settings.choppiness = 0.58f;
            water_settings.foam = 0.12f;
            water_settings.deep_color = {0.000f, 0.000f, 0.000f};    // Dissolved Absorption (0 = pure treated pool)
            water_settings.shallow_color = {0.002f, 0.005f, 0.006f}; // Turbidity / Particles (crystal clear)

            CraftEntity wp;
            wp.name = "Live_Water_Reflecting_Pool";
            wp.kind = EntityKind::Water;
            wp.mesh = bm_water_;
            wp.material = {}; // procedural MAT_WATER -> NOVA-AquaRT Snell refraction + RGB caustics + RT reflections!
            wp.source_path = "Models/Water_Basin_Plane.glb";
            wp.position = {0.0f, 0.05f, -1.6f};
            wp.local_center = {0, 0, 0};
            wp.half_extents = {3.4f, 0.05f, 2.1f};
            wp.casts_shadow = false; // sunlight & spotlights penetrate water directly into submerged basin!
            wp.has_collider = false;
            entities.push_back(std::move(wp));
            add_box("Pool_Iron_Trim_N", { 0.0f, 0.08f, -3.80f}, {7.2f, 0.16f, 0.22f}, bm_iron_mat_, {3.0f, 1.0f});
            add_box("Pool_Iron_Trim_S", { 0.0f, 0.08f,  0.60f}, {7.2f, 0.16f, 0.22f}, bm_iron_mat_, {3.0f, 1.0f});
            add_box("Pool_Iron_Trim_W", {-3.50f, 0.08f, -1.60f}, {0.22f, 0.16f, 4.6f}, bm_iron_mat_, {3.0f, 1.0f});
            add_box("Pool_Iron_Trim_E", { 3.50f, 0.08f, -1.60f}, {0.22f, 0.16f, 4.6f}, bm_iron_mat_, {3.0f, 1.0f});
        }

        // 3. Center Optical Dielectric Glass & Liquid Hero Plinth (extends down to pool basin floor y = -0.62m so
        //    its submerged base refracts & catches dancing Voronoi caustics underwater!)
        add_box("Optical_Center_Plinth", {0.0f, 0.05f, -1.6f}, {1.25f, 1.34f, 1.25f}, bm_dark_plinth_mat_);
        {
            CraftEntity bot;
            bot.name = "Optical_Glass_Bottle";
            bot.kind = EntityKind::Mesh;
            bot.mesh = bm_bottle_;
            bot.material = {}; // MAT_GLASS Snell refraction + Fresnel
            bot.source_path = "Models/Crystal_Bottle.glb";
            bot.material_path = "Materials/Optical_Crystal_Glass.nova.mat.json";
            bot.position = {-0.24f, 0.72f, -1.6f};
            bot.scale = {2.4f, 2.4f, 2.4f};
            bot.local_center = {0.0f, 0.14f, 0.0f};
            bot.half_extents = {0.10f, 0.15f, 0.10f};
            bot.casts_shadow = true;
            bot.has_collider = true;
            entities.push_back(std::move(bot));

            CraftEntity cup;
            cup.name = "Optical_Glass_Tumbler";
            cup.kind = EntityKind::Mesh;
            cup.mesh = bm_cup_;
            cup.material = {}; // MAT_GLASS
            cup.source_path = "Models/Crystal_Tumbler.glb";
            cup.material_path = "Materials/Optical_Crystal_Glass.nova.mat.json";
            cup.position = {0.26f, 0.72f, -1.6f};
            cup.scale = {2.4f, 2.4f, 2.4f};
            cup.local_center = {0.0f, 0.06f, 0.0f};
            cup.half_extents = {0.08f, 0.08f, 0.08f};
            cup.casts_shadow = true;
            cup.has_collider = true;
            entities.push_back(std::move(cup));
        }

        // 4. Seven 4K Hero Material Calibration Spheres on Beveled Plinths (Chrome, Iron, Gold, Copper, Lacquer, Plastic, Clay!)
        struct HeroOrb { const char* name; Vec3 pos; renderer::MaterialId mat; f32 pom; };
        const HeroOrb orbs[] = {
            {"Orb_01_Mirror_Chrome",        {-5.4f, 1.48f, -2.0f}, bm_chrome_mat_,       0.0f},
            {"Orb_02_4K_Brushed_Iron",      {-3.8f, 1.48f, -4.6f}, bm_iron_mat_,         0.0f},
            {"Orb_03_4K_Hammered_Gold",     {-1.9f, 1.48f, -5.6f}, bm_gold_mat_,         0.0f},
            {"Orb_04_4K_Hammered_Copper",   { 0.0f, 1.48f, -6.0f}, bm_copper_mat_,       0.0f},
            {"Orb_05_Cherry_CarPaint",      { 1.9f, 1.48f, -5.6f}, bm_red_lacquer_mat_,  0.0f},
            {"Orb_06_Cobalt_GlossPlastic",  { 3.8f, 1.48f, -4.6f}, bm_blue_polymer_mat_, 0.0f},
            {"Orb_07_Matte_Ceramic_Clay",   { 5.4f, 1.48f, -2.0f}, bm_matte_clay_mat_,   0.0f},
        };
        for (const auto& o : orbs) {
            add_box(std::string(o.name) + "_Plinth", {o.pos.x, 0.43f, o.pos.z}, {0.96f, 0.86f, 0.96f}, bm_dark_plinth_mat_);
            CraftEntity sp;
            sp.name = o.name;
            sp.kind = EntityKind::Mesh;
            sp.mesh = bm_sphere_;
            sp.material = o.mat;
            sp.source_path = "Models/Shader_Sphere.glb";
            sp.material_path = mat_path_for(o.mat);
            sp.position = o.pos;
            sp.local_center = {0, 0, 0};
            sp.half_extents = {0.62f, 0.62f, 0.62f};
            sp.pom_depth = o.pom;
            sp.casts_shadow = true;
            sp.has_collider = true;
            entities.push_back(std::move(sp));
        }

        // 5. 4K Fluted Concrete Gallery Back Wall + Open Skylight Pergola Beams (casts crisp diagonal RT sun shafts!)
        add_box("Gallery_4K_Fluted_BackWall", {0.0f, 3.2f, -9.6f}, {16.8f, 6.4f, 0.55f}, bm_wall_mat_, {2.0f, 1.0f}, 0.018f);
        add_box("Gallery_Left_Colonnade",     {-8.2f, 3.2f, -3.6f}, {0.55f, 6.4f, 12.2f}, bm_wall_mat_, {2.0f, 1.0f}, 0.018f);
        // Open Skylight Roof Beams (dark anodized brushed steel catching golden sun highlights + crisp wall shadows!)
        for (int bi = 0; bi < 4; ++bi) {
            const f32 bz = -8.4f + static_cast<f32>(bi) * 3.1f;
            add_box(std::format("Skylight_Beam_{}", bi + 1), {0.0f, 6.2f, bz}, {16.8f, 0.42f, 0.46f}, bm_beam_mat_);
        }
        // Glowing Frosted Floor Accent Orbs flanking the front pool corners (casts warm shimmer across dark floor & water!)
        {
            for (int oi = 0; oi < 2; ++oi) {
                CraftEntity go;
                go.name = (oi == 0) ? "Floor_Glow_Orb_L" : "Floor_Glow_Orb_R";
                go.kind = EntityKind::Mesh;
                go.mesh = bm_sphere_;
                go.material = bm_glow_orb_mat_;
                go.source_path = "Models/Shader_Sphere.glb";
                go.material_path = "Materials/Warm_Glow_Emissive.nova.mat.json";
                go.position = (oi == 0) ? Vec3{-3.05f, 0.23f, 0.72f} : Vec3{3.05f, 0.23f, 0.72f};
                go.scale = {0.36f, 0.36f, 0.36f};
                go.half_extents = {0.22f, 0.22f, 0.22f};
                go.casts_shadow = false;
                entities.push_back(std::move(go));
            }
        }

        // 6. Right Wing — Cornell GI Color-Bleed Alcove (Crimson vs Cobalt walls + Matte & Chrome test spheres!)
        add_box("Cornell_Crimson_Wall", {6.2f, 2.0f, -6.2f}, {0.28f, 4.0f, 4.4f}, bm_cornell_red_mat_);
        add_box("Cornell_Cobalt_Wall",  {10.6f, 2.0f, -6.2f}, {0.28f, 4.0f, 4.4f}, bm_cornell_blue_mat_);
        add_box("Cornell_Back_Wall",    {8.4f, 2.0f, -8.3f}, {4.6f, 4.0f, 0.28f}, bm_matte_clay_mat_);
        add_box("Cornell_Roof_Slab",    {8.4f, 4.05f, -6.2f}, {4.6f, 0.24f, 4.4f}, bm_matte_clay_mat_);
        {
            CraftEntity cs1;
            cs1.name = "Cornell_Matte_GI_Sphere";
            cs1.kind = EntityKind::Mesh;
            cs1.mesh = bm_sphere_;
            cs1.material = bm_matte_clay_mat_;
            cs1.source_path = "Models/Shader_Sphere.glb";
            cs1.material_path = "Materials/Matte_Ceramic_Clay.nova.mat.json";
            cs1.position = {7.6f, 0.62f, -6.4f};
            cs1.half_extents = {0.62f, 0.62f, 0.62f};
            entities.push_back(std::move(cs1));

            CraftEntity cs2;
            cs2.name = "Cornell_Chrome_GI_Sphere";
            cs2.kind = EntityKind::Mesh;
            cs2.mesh = bm_sphere_;
            cs2.material = bm_chrome_mat_;
            cs2.source_path = "Models/Shader_Sphere.glb";
            cs2.material_path = "Materials/Mirror_Chrome.nova.mat.json";
            cs2.position = {9.2f, 0.62f, -5.8f};
            cs2.half_extents = {0.62f, 0.62f, 0.62f};
            entities.push_back(std::move(cs2));
        }

        // 7. Emissive Neon Light Pillars + Warm Pool Cove LED Strips + 3 Grazing Golden IES Wall Cones + Distant Alpine Mountains!
        add_box("Neon_Amber_Pillar", {-6.8f, 2.4f, -8.8f}, {0.22f, 4.6f, 0.22f}, bm_neon_amber_mat_);
        entities.back().casts_shadow = false;
        add_box("Neon_Cyan_Pillar",  { 5.0f, 2.4f, -8.8f}, {0.22f, 4.6f, 0.22f}, bm_neon_cyan_mat_);
        entities.back().casts_shadow = false;
        // Warm golden cove LED accents along front corners of the water pool (reflects cleanly on the polished dark slate floor!)
        add_box("Pool_LED_Front_L", {-2.85f, 0.17f, 0.60f}, {1.20f, 0.04f, 0.08f}, bm_neon_amber_mat_);
        entities.back().casts_shadow = false;
        add_box("Pool_LED_Front_R", { 2.85f, 0.17f, 0.60f}, {1.20f, 0.04f, 0.08f}, bm_neon_amber_mat_);
        entities.back().casts_shadow = false;

        auto add_accent_pt = [&](std::string name, Vec3 pos, Vec3 col, f32 intensity, f32 range) {
            CraftEntity l;
            l.name = std::move(name);
            l.kind = EntityKind::PointLight;
            l.mesh = m_light_;
            l.position = pos;
            l.half_extents = {0.2f, 0.2f, 0.2f};
            l.light->type = renderer::LightType::Point;
            l.light->color = col;
            l.light->intensity = intensity;
            l.light->range = range;
            l.light->radius = 0.12f;
            l.light->shadows = true;
            l.casts_shadow = false;
            l.has_collider = false;
            entities.push_back(std::move(l));
        };
        add_accent_pt("Pool_Cove_Glow_L", {-2.85f, 0.32f, 0.85f}, {1.00f, 0.70f, 0.30f}, 11.0f, 7.5f);
        add_accent_pt("Pool_Cove_Glow_R", { 2.85f, 0.32f, 0.85f}, {1.00f, 0.70f, 0.30f}, 11.0f, 7.5f);
        add_accent_pt("Floor_Orb_Glow_L", {-4.80f, 0.38f, 1.25f}, {1.00f, 0.88f, 0.68f}, 12.0f, 8.0f);
        add_accent_pt("Neon_Amber_Fill",  {-6.55f, 2.20f, -8.4f}, {1.00f, 0.66f, 0.26f}, 16.0f, 11.0f);
        add_accent_pt("Neon_Cyan_Fill",   { 4.75f, 2.20f, -8.4f}, {0.20f, 0.86f, 1.00f}, 16.0f, 11.0f);

        auto add_ies_spot = [&](std::string name, Vec3 pos, Vec3 col, f32 intensity, renderer::IesProfile ies) {
            CraftEntity l;
            l.name = std::move(name);
            l.kind = EntityKind::PointLight;
            l.mesh = m_light_;
            l.position = pos;
            l.rotation_deg = {-90.0f, 0.0f, 0.0f};
            l.half_extents = {0.3f, 0.3f, 0.3f};
            l.light->type = renderer::LightType::Spot;
            l.light->color = col;
            l.light->intensity = intensity;
            l.light->range = 16.0f;
            l.light->inner_deg = 16.0f;
            l.light->outer_deg = 54.0f;
            l.light->ies = ies;
            l.light->shadows = true;
            l.casts_shadow = false;
            l.has_collider = false;
            entities.push_back(std::move(l));
        };
        // Positioned close to the stucco back wall (z = -9.02) so each IES lamp carves a crisp golden light fan!
        add_ies_spot("IES_Starburst_Left",  {-4.2f, 4.75f, -9.02f}, {1.00f, 0.78f, 0.48f}, 240.0f, renderer::IesProfile::StarburstWall);
        add_ies_spot("IES_StreetLamp_Mid",  { 0.0f, 4.75f, -9.02f}, {1.00f, 0.80f, 0.52f}, 260.0f, renderer::IesProfile::StreetLamp);
        add_ies_spot("IES_Headlight_Right", { 3.6f, 4.75f, -9.02f}, {1.00f, 0.78f, 0.48f}, 240.0f, renderer::IesProfile::Headlight);

        // Materialize Gallery_Showcase.nova.json into Assets/Scenes/ if missing + rescan VFS immediately!
        {
            std::error_code ec;
            const auto scn_dir = asset_vfs_.root() / "Scenes";
            std::filesystem::create_directories(scn_dir, ec);
            const auto scn_file = scn_dir / "Gallery_Showcase.nova.json";
            if (!std::filesystem::exists(scn_file, ec)) {
                const auto saved_cur = current_scene_path;
                const bool saved_dirty = scene_dirty;
                (void)save_scene_json(scn_file);
                current_scene_path = saved_cur;
                scene_dirty = saved_dirty;
            }
            asset_vfs_.rescan_now();
        }

        // Hero Camera framing ALL 7 4K material orbs, Live Water Pool, Optical Glass, Cornell GI, IES Wall & Volumetric Sky!
        requested_cam_pos = {0.0f, 2.35f, 6.4f};
        const Vec3 dir = math::normalize(Vec3{0.0f, 1.15f, -4.5f} - requested_cam_pos);
        requested_cam_yaw = std::atan2(dir.z, dir.x);
        requested_cam_pitch = std::asin(std::clamp(dir.y, -0.98f, 0.98f));
        camera_reset_requested = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast("Loaded 4K Gallery Showcase — Models, Materials & Textures ready in Content Browser!");
    }

    void load_village_scene(renderer::WorldRenderer& world) {
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = false;
        clay_scene = false;
        bm_scene_active_ = false;
        inspect_sky = false;
        apply_sky_preset(0);
        entities.clear();
        auto add_village = [&](std::string n, renderer::MeshId m, renderer::MaterialId mat, Vec3 center, Vec3 half,
                               bool shadow, f32 pom) {
            CraftEntity e;
            e.name = std::move(n);
            e.mesh = m;
            e.material = mat;
            e.local_center = center;
            e.half_extents = half;
            e.casts_shadow = shadow;
            e.pom_depth = pom;
            e.is_static_village = true;
            e.has_collider = false;
            entities.push_back(std::move(e));
        };
        add_village("Village_Stone_Walls", village_meshes_[0], mats_.stone_wall,   {-2.3f, 0.8f, 6.0f},  {0.5f, 0.8f, 6.0f},  true,  0.022f);
        add_village("Village_Dirt_Road",   village_meshes_[1], mats_.dirt_road,    { 0.0f, 0.05f, 0.0f}, {2.4f, 0.1f, 12.0f}, false, 0.020f);
        add_village("Village_Wet_Mud",     village_meshes_[2], mats_.mud_patches,  { 0.0f, 0.05f, 1.3f}, {1.6f, 0.1f, 2.4f},  false, 0.018f);
        add_village("Village_Forest_Bed",  village_meshes_[3], mats_.forest_floor, {-1.7f, 0.05f, 5.8f}, {1.4f, 0.1f, 2.2f},  false, 0.018f);
        add_village("Village_Wood_Props",  village_meshes_[4], mats_.wood_props,   {-3.1f, 1.2f, -1.0f}, {0.8f, 1.2f, 2.5f},  true,  0.016f);
        add_village("Village_Olive_Bark",  village_meshes_[5], mats_.tree_bark,    {-3.2f, 2.2f, 3.5f},  {0.6f, 2.2f, 0.6f},  true,  0.020f);

        CraftEntity crate;
        crate.name = "Supply_Crate_01";
        crate.mesh = m_crate_;
        crate.material = mats_.wood_props;
        crate.position = {1.35f, village::terrain_height(1.35f, 4.2f) + 0.02f, 4.2f};
        crate.rotation_deg = {0.0f, -22.0f, 0.0f};
        crate.scale = {1.0f, 1.0f, 1.0f};
        crate.local_center = {0, 0.425f, 0};
        crate.half_extents = {0.425f, 0.425f, 0.425f};
        crate.pom_depth = 0.024f;
        crate.world_lock_uv = true;
        entities.push_back(crate);
        selected = static_cast<int>(entities.size()) - 1;
        requested_cam_pos = {0.4f, village::terrain_height(0.4f, 9.2f) + 2.05f, 9.2f};
        requested_cam_yaw = math::radians(-90.0f);
        requested_cam_pitch = math::radians(-6.0f);
        camera_reset_requested = true;
        world.invalidate_contact_ao();
        toast("Loaded Village Scene");
    }

    // =========================================================================
    // NOVA ENGINE TECH SHOWCASE DEMO LEVEL (All Systems Unified in 1 Courtyard)
    // Showcases in one playable, golden-hour architectural plaza:
    //   1. WP1+WP2+WP3: Live GPU FFT Ocean + SWE + AquaRT Basin + Archimedes Buoyancy + Whitewater
    //   2. NOVA Grid Material Box: All 10 procedural PBR variants (Clean -> Sci-Fi) with Steep POM
    //   3. WP5 Unified Jolt 5.2 Voronoi Fracture Wall + Dynamic Physics Crates beside the water
    //   4. Hardware RT Reflections & Optical Glass: 4 Hero PBR Orbs + Snell Glass Bottle
    //   5. Live Verlet Cloth Banner + Architectural RT MegaLights Point Lights
    //   6. Playable Player Spawn Pawn (Press F5!) + Cinema Camera Actor + Aperiodic Volumetric Clouds
    // =========================================================================
    void load_tech_showcase_demo(renderer::WorldRenderer& world) {
        exit_mesh_edit_mode();
        exit_cine_camera_pilot();
        if (physics_sim_in_editor_) stop_editor_physics_sim(world, false);
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = true;
        clay_scene = false;
        bm_scene_active_ = false;
        fracture_arena_active_ = false;
        inspect_sky = false;
        inspect_camera = false;
        entities.clear();
        clear_fracture_placed();
        rigid_world_.clear();
        clear_undo_history();
        selected = -1;

        // Golden-Hour Pure-Sky + Aperiodic Volumetric Clouds + AgX Filmic Tonemap
        apply_sky_preset(0);
        sky.sun_hour = 16.35f;
        sky.sun_azimuth = 134.0f;
        sky.sun_tilt = 56.0f;
        sky.cloud_coverage = 0.52f;
        sky.cloud_density = 1.05f;
        sky.tonemap_mode = 3; // NOVA Look

        // Activate WP1 GPU FFT Spectral Ocean + Interactive Shallow Water (SWE) calibrated to the 13.8m x 8.2m basin!
        set_gpu_water_enabled(true, true);
        studio_ocean_params_.resolution = 128u;
        studio_ocean_params_.wind_speed = 4.2f;
        studio_ocean_params_.fetch_km = 5.0f;
        studio_ocean_params_.depth_m = 4.0f;
        studio_ocean_params_.swell = 0.0f;
        studio_ocean_params_.choppiness = 0.35f;
        studio_ocean_params_.patch_size = {24.0f, 7.5f, 2.2f};
        ocean_preset_idx_ = 4; // LAKE / calm basin waves (stays 100% inside the steel rim!)
        water_settings.wave_height = 0.035f;
        water_settings.wavelength = 3.2f;
        water_settings.choppiness = 0.45f;
        water_settings.foam = 0.35f;
        water_settings.deep_color = {0.005f, 0.002f, 0.000f};    // Jerlov I Tropical Dissolved Absorption
        water_settings.shallow_color = {0.006f, 0.022f, 0.030f}; // Jerlov I Tropical Turbidity / Particles

        world.begin_upload_batch();

        const renderer::MeshId demo_cube = world.upload(renderer::make_cube(1.0f));

        // Helper: box slab entity
        auto add_box = [&](std::string name, Vec3 pos, Vec3 sz, renderer::MaterialId mat,
                           bool collider = true, bool dynamic_body = false, f32 pom = 0.018f) -> int {
            CraftEntity e{};
            e.name = std::move(name);
            e.kind = EntityKind::Mesh;
            e.mesh = demo_cube;
            e.material = mat;
            e.position = pos;
            e.scale = sz;
            e.local_center = {0.0f, 0.0f, 0.0f};
            e.half_extents = {sz.x * 0.5f, sz.y * 0.5f, sz.z * 0.5f};
            e.world_lock_uv = true;
            e.pom_depth = pom;
            e.casts_shadow = true;
            e.has_collider = collider;
            e.phys.shape = physics::ShapeType::Box;
            e.phys.body_type = dynamic_body ? physics::BodyType::Dynamic : physics::BodyType::Static;
            e.phys.material = physics::PhysicsMaterialPreset::Concrete;
            entities.push_back(std::move(e));
            return static_cast<int>(entities.size()) - 1;
        };

        // Shared clean architectural materials
        renderer::PbrMaterial m_slate{};
        m_slate.base_color_factor = {0.10f, 0.12f, 0.14f, 1.0f};
        m_slate.roughness = 0.42f;
        m_slate.metallic = 0.05f;
        const renderer::MaterialId mat_slate = world.add_material(m_slate);

        renderer::PbrMaterial m_steel{};
        m_steel.base_color_factor = {0.48f, 0.52f, 0.58f, 1.0f};
        m_steel.roughness = 0.24f;
        m_steel.metallic = 0.92f;
        const renderer::MaterialId mat_steel = world.add_material(m_steel);

        renderer::PbrMaterial m_plinth{};
        m_plinth.base_color_factor = {0.78f, 0.76f, 0.72f, 1.0f};
        m_plinth.roughness = 0.58f;
        m_plinth.metallic = 0.0f;
        const renderer::MaterialId mat_plinth = world.add_material(m_plinth);

        // 1. SEAMLESS LIMESTONE PAVER COURTYARD (56m x 56m) framing a recessed 14.0m x 8.4m Crystal Water Basin!
        // Basin opening: x in [-7.0, +7.0], z in [-9.2, -0.8]
        add_box("Plaza_Floor_South", {  0.0f, -0.25f,  13.6f}, {56.0f, 0.50f, 28.8f}, limestone_paver_mat_, true, false, 0.026f);
        add_box("Plaza_Floor_North", {  0.0f, -0.25f, -18.6f}, {56.0f, 0.50f, 18.8f}, limestone_paver_mat_, true, false, 0.026f);
        add_box("Plaza_Floor_West",  {-17.5f, -0.25f,  -5.0f}, {21.0f, 0.50f,  8.4f}, limestone_paver_mat_, true, false, 0.026f);
        add_box("Plaza_Floor_East",  { 17.5f, -0.25f,  -5.0f}, {21.0f, 0.50f,  8.4f}, limestone_paver_mat_, true, false, 0.026f);

        // 2. STATION 1 — RECESSED CRYSTAL WATER BASIN + LIVE GPU FFT OCEAN / SWE + ARCHIMEDES BUOYANCY!
        add_box("WaterBasin_Floor",  { 0.0f, -1.15f, -5.0f}, {14.6f, 0.30f, 9.0f}, mat_slate, true, false, 0.0f);
        add_box("WaterBasin_Rim_N",  { 0.0f,  0.04f, -9.28f}, {14.4f, 0.14f, 0.24f}, mat_steel, true, false, 0.0f);
        add_box("WaterBasin_Rim_S",  { 0.0f,  0.04f, -0.72f}, {14.4f, 0.14f, 0.24f}, mat_steel, true, false, 0.0f);
        add_box("WaterBasin_Rim_W",  {-7.08f, 0.04f, -5.00f}, { 0.24f, 0.14f, 8.80f}, mat_steel, true, false, 0.0f);
        add_box("WaterBasin_Rim_E",  { 7.08f, 0.04f, -5.00f}, { 0.24f, 0.14f, 8.80f}, mat_steel, true, false, 0.0f);

        {
            renderer::MeshData wm = renderer::make_water_mesh(13.8f, 8.2f, 80, 52, 0.0f);
            for (auto& v : wm.vertices) {
                v.color.x = 1.0f; // enables mainVS GPU FFT Ocean + SWE + Gerstner wave displacement!
            }
            CraftEntity wp{};
            wp.name = "Demo_Live_Ocean_SWE_Basin";
            wp.kind = EntityKind::Water;
            wp.mesh = world.upload(wm);
            wp.material = {}; // procedural MAT_WATER -> NOVA-AquaRT Snell refraction + RGB caustics + RT reflections!
            wp.position = {0.0f, -0.06f, -5.0f};
            wp.scale = {1.0f, 1.0f, 1.0f};
            wp.half_extents = {6.9f, 0.45f, 4.1f};
            wp.casts_shadow = false;
            wp.has_collider = false;
            wp.water_buoyancy_enabled = true;
            entities.push_back(std::move(wp));
        }

        // Floating Archimedes Buoyancy Crates bobbing on the live water basin
        for (int bi = 0; bi < 2; ++bi) {
            CraftEntity bc{};
            bc.name = std::format("Buoyancy_Crate_{:02d}", bi + 1);
            bc.mesh = m_crate_;
            bc.material = mats_.wood_props;
            bc.position = {bi == 0 ? -2.4f : 2.6f, 0.18f, bi == 0 ? -4.4f : -5.6f};
            bc.rotation_deg = {0.0f, bi == 0 ? 18.0f : -32.0f, 0.0f};
            bc.local_center = {0.0f, 0.42f, 0.0f};
            bc.half_extents = {0.42f, 0.42f, 0.42f};
            bc.pom_depth = 0.022f;
            bc.has_collider = true;
            bc.phys.body_type = physics::BodyType::Dynamic;
            bc.phys.shape = physics::ShapeType::Box;
            bc.phys.material = physics::PhysicsMaterialPreset::Wood;
            bc.float_on_water = true;
            bc.buoyancy_density = 360.0f;
            entities.push_back(std::move(bc));
        }

        // 3. STATION 2 — ALL 10 NOVA GRID MATERIAL BOX VARIANTS (2x5 Exhibition Lineup on Front-Left Promenade)
        {
            renderer::GridBoxConfig base_gb{};
            base_gb.size = {1.0f, 1.0f, 1.0f};
            base_gb.bevel = 0.026f;
            base_gb.grid_density = 8u;
            base_gb.resolution = 256u; // crisp & fast (<60ms total for all 10 variants!)
            const renderer::MeshId shared_gb_mesh = world.upload(renderer::make_grid_box_mesh(base_gb, false));

            for (u32 vi = 0; vi < static_cast<u32>(renderer::GridBoxVariant::Count); ++vi) {
                renderer::GridBoxConfig vc = base_gb;
                vc.variant = static_cast<renderer::GridBoxVariant>(vi);
                vc.seed = 1u + vi * 5u;
                const renderer::GridBoxPbrMaps maps = renderer::make_grid_box_maps(vc);
                const renderer::MaterialId mat_id = upload_grid_box_material(world, vc, maps);

                const int col = static_cast<int>(vi % 5u);
                const int row = static_cast<int>(vi / 5u);
                const Vec3 pos{-10.8f + static_cast<f32>(col) * 1.32f, 0.0f, 1.25f + static_cast<f32>(row) * 1.48f};

                CraftEntity gb{};
                gb.name = std::format("GridBox_{:02d}_{}", vi + 1u, renderer::grid_box_variant_name(vc.variant));
                gb.kind = EntityKind::GridBox;
                gb.mesh = shared_gb_mesh;
                gb.material = mat_id;
                gb.position = pos;
                gb.rotation_deg = {0.0f, 14.0f, 0.0f};
                gb.local_center = {0.0f, 0.50f, 0.0f};
                gb.half_extents = {0.50f, 0.50f, 0.50f};
                gb.pom_depth = vc.pom_depth;
                gb.world_lock_uv = true;
                gb.casts_shadow = true;
                gb.has_collider = true;
                gb.phys.shape = physics::ShapeType::Box;
                gb.grid_box_cfg = vc;
                entities.push_back(std::move(gb));
            }
        }

        // 4. STATION 3 — BACK-CENTER HARDWARE RT PBR ORBS PAVILION (Mirror Chrome, Hammered Gold, Copper, Clearcoat Cobalt)
        {
            const renderer::MeshId orb_mesh = world.upload(benchmark::make_hero_sphere(0.60f, 64, 48));
            struct OrbSpec { const char* name; Vec4 col; f32 met; f32 rgh; f32 cc; };
            const OrbSpec specs[4] = {
                {"RT_Orb_MirrorChrome",   {0.96f, 0.97f, 0.99f, 1.0f}, 1.00f, 0.03f, 0.0f},
                {"RT_Orb_HammeredGold",   {0.98f, 0.78f, 0.34f, 1.0f}, 1.00f, 0.14f, 0.0f},
                {"RT_Orb_BrushedCopper",  {0.92f, 0.52f, 0.34f, 1.0f}, 1.00f, 0.22f, 0.0f},
                {"RT_Orb_CobaltClearcoat",{0.12f, 0.36f, 0.92f, 1.0f}, 0.05f, 0.16f, 1.0f},
            };
            for (int oi = 0; oi < 4; ++oi) {
                const f32 ox = -4.2f + static_cast<f32>(oi) * 2.8f;
                const f32 oz = -10.8f;
                add_box(std::format("RT_Plinth_{:02d}", oi + 1), {ox, 0.55f, oz}, {1.25f, 1.10f, 1.25f}, mat_plinth, true, false, 0.0f);

                renderer::PbrMaterial om{};
                om.base_color_factor = specs[oi].col;
                om.metallic = specs[oi].met;
                om.roughness = specs[oi].rgh;
                om.clearcoat_factor = specs[oi].cc;
                om.clearcoat_roughness = 0.06f;
                CraftEntity orb{};
                orb.name = specs[oi].name;
                orb.mesh = orb_mesh;
                orb.material = world.add_material(om);
                orb.position = {ox, 1.72f, oz};
                orb.half_extents = {0.60f, 0.60f, 0.60f};
                orb.casts_shadow = true;
                orb.has_collider = true;
                orb.phys.shape = physics::ShapeType::Sphere;
                entities.push_back(std::move(orb));
            }
        }

        // Front-Center Optical Glass Plinth (Snell Refraction + Chromatic Dispersion + Liquid)
        add_box("Optical_Glass_Plinth", {0.0f, 0.45f, 0.65f}, {1.10f, 0.90f, 1.10f}, mat_plinth, true, false, 0.0f);

        // Dynamic Physics Crate Pyramid on Front-Right Plaza
        for (int ci = 0; ci < 3; ++ci) {
            const Vec3 cp = (ci == 0) ? Vec3{6.4f, 0.0f, 1.8f}
                          : (ci == 1) ? Vec3{7.35f, 0.0f, 1.8f}
                                      : Vec3{6.88f, 0.86f, 1.8f};
            CraftEntity cr{};
            cr.name = std::format("Physics_Crate_{:02d}", ci + 1);
            cr.mesh = m_crate_;
            cr.material = mats_.wood_props;
            cr.position = cp;
            cr.local_center = {0.0f, 0.425f, 0.0f};
            cr.half_extents = {0.425f, 0.425f, 0.425f};
            cr.pom_depth = 0.022f;
            cr.has_collider = true;
            cr.phys.body_type = physics::BodyType::Dynamic;
            cr.phys.shape = physics::ShapeType::Box;
            cr.phys.material = physics::PhysicsMaterialPreset::Wood;
            entities.push_back(std::move(cr));
        }

        world.end_upload_batch();

        // 5. STATION 4 — OPTICAL GLASS BOTTLE + WP5 UNIFIED VORONOI FRACTURE WALL + VERLET CLOTH + MEGALIGHTS!
        spawn_glass_bottle(world, {0.0f, 0.92f, 0.65f});
        spawn_destructible_wall(world, {8.6f, 0.0f, -4.8f});
        spawn_cloth(world, {-8.6f, 3.3f, -5.0f});

        // 4 Architectural RT MegaLights Point Lights (warm gallery key + cyan sci-fi accent + amber wall rim)
        auto add_demo_light = [&](Vec3 p, Vec3 col, f32 inten, f32 rng) {
            const int li = spawn_point_light(world, p);
            if (li >= 0 && li < static_cast<int>(entities.size())) {
                entities[static_cast<usize>(li)].light->color = col;
                entities[static_cast<usize>(li)].light->intensity = inten;
                entities[static_cast<usize>(li)].light->range = rng;
                entities[static_cast<usize>(li)].light->shadows = true;
            }
        };
        add_demo_light({-8.2f, 3.2f,  2.4f}, {0.98f, 0.72f, 0.36f}, 24.0f, 18.0f);
        add_demo_light({-4.6f, 2.2f,  2.8f}, {0.16f, 0.84f, 1.00f}, 16.0f, 14.0f);
        add_demo_light({ 8.4f, 3.4f, -3.2f}, {1.00f, 0.56f, 0.24f}, 26.0f, 18.0f);
        add_demo_light({ 0.0f, 3.8f, -9.8f}, {0.96f, 0.88f, 0.74f}, 22.0f, 18.0f);

        // 6. STATION 5 — READY-TO-PLAY PLAYER PAWN (F5) + HERO CINEMA CAMERA
        spawn_player_pawn(world, {0.0f, 0.0f, 7.6f}, 0.0f);
        spawn_cine_camera(world, {0.0f, 3.8f, 10.6f}, {-15.0f, 0.0f, 0.0f});

        selected = -1;
        requested_cam_pos = {0.0f, 4.35f, 11.4f};
        const Vec3 dir = math::normalize(Vec3{0.0f, 1.15f, -4.5f} - requested_cam_pos);
        requested_cam_yaw = std::atan2(dir.z, dir.x);
        requested_cam_pitch = std::asin(std::clamp(dir.y, -0.98f, 0.98f));
        camera_reset_requested = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast("Loaded NOVA Tech Showcase Demo — Ocean/SWE, 10 Grid Boxes, WP5 Fracture Wall, RT Orbs, Cloth & Playable Pawn (F5)!");
    }

    // Spawn a 3D PBR Ground Plane
