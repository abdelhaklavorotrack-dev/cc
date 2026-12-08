    // ---- Standalone Exported Game Auto-Detection (`nova_game.json` beside .exe or `--game <manifest>`) ----
    bool standalone_game_mode = false;
    bool standalone_paused = false;
    guerrilla::GameExportConfig standalone_cfg{};
    std::filesystem::path standalone_root{};
    {
        std::filesystem::path manifest_p;
        if (!game_manifest_arg.empty()) {
            manifest_p = std::filesystem::path(game_manifest_arg);
        } else if (!force_editor) {
            std::error_code ec;
            const std::filesystem::path exe_dir = craft::Studio::current_executable_path().parent_path();
            if (!exe_dir.empty() && std::filesystem::exists(exe_dir / "nova_game.json", ec)) {
                manifest_p = exe_dir / "nova_game.json";
            }
        }
        if (!manifest_p.empty() && guerrilla::load_game_manifest(manifest_p, standalone_cfg)) {
            standalone_game_mode = true;
            standalone_root = manifest_p.parent_path();
            wdesc.title = standalone_cfg.title;
            wdesc.borderless_chrome = false;
            if (!cli_width_set) wdesc.width = standalone_cfg.width;
            if (!cli_height_set) wdesc.height = standalone_cfg.height;
            if (!cli_novsync_set) ddesc.vsync = standalone_cfg.vsync;
            NOVA_INFO("GameRuntime", "Standalone Game Mode: '{}' v{} | scene='{}' | {}x{} {}",
                      standalone_cfg.title, standalone_cfg.version, standalone_cfg.start_scene,
                      wdesc.width, wdesc.height, standalone_cfg.fullscreen ? "Fullscreen" : "Windowed");
        }
    }

#if defined(NOVA_SHIPPING_GAME)
    // The shipping runtime only plays an exported game. Without nova_game.json it never falls back to the Studio.
    if (!standalone_game_mode) {
#ifdef _WIN32
        MessageBoxW(nullptr, L"This game is missing nova_game.json (or the file is damaged).\nPlease reinstall the game.",
                    L"NOVA Game", MB_OK | MB_ICONERROR);
#endif
        return 1;
    }
#endif

    // NOVA ZERO-WAIT BOOT: measure total launch-to-interactive latency!
    Stopwatch boot_timer;
    guerrilla::SplashScreen splash(!headless);
    splash.set_progress(0.10f, "Initializing Vulkan 1.3 & Binary PSO Cache...");
    wdesc.hidden = !headless;
    auto window = platform::create_window(wdesc);
    if (!window) {
        NOVA_FATAL("Guerrilla", "could not create a window");
        return 1;
    }
    ddesc.window = headless ? nullptr : window.get();
    ddesc.width = wdesc.width;
    ddesc.height = wdesc.height;
    auto device = rhi::Device::create(ddesc);
    if (!device) {
        NOVA_ERROR("Guerrilla", "no usable Vulkan 1.3 GPU found");
#ifdef _WIN32
        if (!headless) {
            MessageBoxA(nullptr,
                        "NOVA Studio requires a GPU driver supporting Vulkan 1.1+.\n\n"
                        "Please update your graphics driver and try again.",
                        "NOVA Studio - GPU Driver Update Required", MB_OK | MB_ICONERROR);
        }
#endif
        return kExitNoGpu;
    }
    const SmartAdaptProfile smart = detect_smart_hardware_profile(device->info());
    if (!quality_explicit || quality_name == "auto") {
        quality_name = smart.quality_name;
    }
    const auto quality = quality_preset(quality_name, device->info().software);
    if (!quality) {
        NOVA_ERROR("Guerrilla", "unknown --quality '{}' (auto, ultra, high, medium, low)", quality_name);
        return 1;
    }
    NOVA_INFO("AutoAdapt", "GPU '{}' -> Tier {} ({}) | quality={} | RT={} | DLSS={} | shadows={} | scale={:.2f}",
              device->info().device_name, smart.tier, smart.label, quality_name,
              smart.enable_rt ? "ON" : "OFF", device->info().dlss ? "READY" : "OFF",
              quality->shadow_map, quality->render_scale);
    splash.set_progress(0.38f, "NOVA Zero-Wait Boot: Core Viewport Pipelines...");
    // Interactive desktop launches with async_rt=true: core viewport opens IMMEDIATELY while all 36
    // Hardware RT + Path Tracing + MegaLights pipelines compile on background CPU cores!
    renderer::WorldRenderer world(*device, quality->shadow_map, /*async_rt=*/!headless);
    if (!world.valid()) {
        return 1;
    }
    // Standalone drop-in NextGenRenderer: allocated lazily only when toggled ON (0 MB VRAM when off).
    std::unique_ptr<renderer::NextGenRenderer> nextgen;

    // ---- level & NOVA Craft Studio
    splash.set_progress(0.62f, "Streaming World & PBR Textures (DMA Ring)...");
    Stopwatch build_timer;
    const village::Scene scene = village::build_scene();
    world.begin_upload_batch();
    const village::VillageMaterials mats = village::upload_village_materials(world);
    const renderer::MeshId wall_mesh   = world.upload(scene.stone_walls);
    const renderer::MeshId dirt_mesh   = world.upload(scene.dirt_road);
    const renderer::MeshId mud_mesh    = world.upload(scene.mud_patches);
    const renderer::MeshId forest_mesh = world.upload(scene.forest_floor);
    const renderer::MeshId wood_mesh   = world.upload(scene.wood_props);
    const renderer::MeshId bark_mesh   = world.upload(scene.tree_bark);

    // Base procedural village layers; the 6 PBR layers + dropped prefabs are live-editable inside studio.entities!
    std::vector<WorldDrawItem> level = {
        {world.upload(scene.terrain)},
        {world.upload(scene.opaque)},
        {world.upload(scene.foliage)},
        {world.upload(scene.two_sided), Mat4::identity(), true},
        {world.upload(scene.water), Mat4::identity(), false, false},
    };
    world.end_upload_batch();

    splash.set_progress(0.82f, "Preparing NOVA PRISM Studio & Assets...");
    renderer::UiOverlay ui_overlay(*device);
    craft::Studio studio;
    video::CineStreamRecorder video_rec;
    studio.init(world, mats, wall_mesh, dirt_mesh, mud_mesh, forest_mesh, wood_mesh, bark_mesh);
    world.set_texture_max_size(studio.texture_cap_for(device->vram_stats().total_bytes)); // before any scene loads
    studio.sync_texture_streaming(world); // also before any scene loads: cached textures then start as mip tails
    // Desktop startup opens the project hub unless a scene/template or standalone game was requested.
    studio.standalone_game_mode = standalone_game_mode;
    studio.standalone_game_title = standalone_cfg.title;
    if (standalone_game_mode) {
        studio.project_hub = false;
        studio.ui_visible = false;
        studio.play_fullscreen = true;
        studio.play_debug_hotkeys = false;
        const std::filesystem::path game_assets = standalone_root / standalone_cfg.assets_root;
        std::error_code gec;
        if (std::filesystem::exists(game_assets, gec)) {
            studio.mount_standalone_assets(game_assets);
        }
        const std::filesystem::path start_scene_p = game_assets / standalone_cfg.start_scene;
        if (std::filesystem::exists(start_scene_p, gec)) {
            (void)studio.load_scene_json(start_scene_p, world);
        } else {
            studio.create_new_scene(world, true);
        }
        studio.editor_mode = true;
        studio.enter_play_mode();
        if (!headless && standalone_cfg.fullscreen && !window->is_fullscreen()) {
            window->toggle_fullscreen();
        }
    } else {
        studio.editor_mode = force_editor ? true : (force_play ? false : !headless);
        if (force_play) studio.play_fullscreen = true;
        if (start_demo_scene) {
            studio.load_tech_showcase_demo(world);
        } else if (start_benchmark_scene) {
            studio.load_shader_benchmark_scene(world);
        } else if (start_clay_scene) {
            studio.load_clay_gi_scene(world);
        } else if (start_rose_scene) {
            studio.load_rose_de_mai_showcase(world);
        } else if (start_dark_empty) {
            studio.load_pitch_black_empty_level(world);
        } else if (start_new_scene) {
            studio.create_new_scene(world, true);
        } else if (force_village) {
            studio.load_village_scene(world);
        } else if (!headless && !force_play && drop_model_path.empty()) {
            studio.project_hub = true;
        }
    }
    if (!scene_check_in_arg.empty()) {
        // Regression check for refactors (tools/scene_check.py): the same scene loaded and saved by two builds
        // must produce the same file.
        const bool ok = studio.run_scene_check(scene_check_in_arg, scene_check_out_arg, world);
        NOVA_INFO("SceneCheck", "{} -> {}: {}", scene_check_in_arg, scene_check_out_arg, ok ? "OK" : "FAILED");
        return ok ? 0 : 1;
    }
    if (!export_game_dir_arg.empty()) {
        guerrilla::GameExportConfig ecfg{};
        ecfg.title = "NOVA_Export_Test";
        ecfg.exe_name = "NOVA_Export_Test.exe";
        ecfg.start_scene = "Scenes/MainLevel.nscene";
        ecfg.include_dlss = false; // fast lightweight CLI export
        const auto eres = studio.export_standalone_game(ecfg, std::filesystem::path(export_game_dir_arg));
        if (eres.ok) {
            NOVA_INFO("ExportGame", "CLI Export OK -> {} ({} files, {:.1f} MB)",
                      eres.output_dir.string(), eres.files_copied,
                      static_cast<f64>(eres.total_bytes) / (1024.0 * 1024.0));
            return 0;
        }
        NOVA_ERROR("ExportGame", "CLI Export FAILED: {}", eres.error);
        return 1;
    }
    studio.scene_dirty = false;
    if (start_hide_ui) {
        studio.ui_visible = false;
    }
    if (!drop_model_path.empty()) {
        const f32 gy = studio.ground_height_at(0.0f, 0.0f);
        studio.import_gltf_model(drop_model_path, world, {0.0f, gy + 0.01f, 0.0f}, 2.4f);
    }
    if (has_cam_override) {
        studio.pause_rose_tour();
        studio.requested_cam_pos = {cam_pos_override.x,
                                    studio.ground_height_at(cam_pos_override.x, cam_pos_override.z) + cam_pos_override.y,
                                    cam_pos_override.z};
        studio.requested_cam_yaw = math::radians(cam_yaw_deg);
        studio.requested_cam_pitch = math::radians(cam_pitch_deg);
        studio.camera_reset_requested = true;
    }
    if (start_megalights) {
        studio.toggle_megalights_showcase(studio.requested_cam_pos);
    }
    if (start_ocean || start_swe) {
        studio.set_gpu_water_enabled(start_ocean, start_swe);
    }
    if (start_pathtrace) {
        studio.render_controls.path_tracing = true;
        studio.render_controls.ray_tracing = true;
        if (start_pt_raw) {
            studio.render_controls.pt_denoise = false;
        }
    }
    if (start_nextgen_pt) {
        studio.render_controls.nextgen_pt = true;
        if (start_pt_raw) {
            studio.render_controls.pt_denoise = false;
        }
    }
    if (!start_dlss.empty() && start_dlss != "off") {
        studio.render_controls.upscaler = renderer::Upscaler::DLSS;
        if (start_dlss == "dlaa" || start_dlss == "native") {
            studio.render_controls.upscale_quality = renderer::UpscaleQuality::Native;
        } else if (start_dlss == "balanced") {
            studio.render_controls.upscale_quality = renderer::UpscaleQuality::Balanced;
        } else if (start_dlss == "performance" || start_dlss == "perf") {
            studio.render_controls.upscale_quality = renderer::UpscaleQuality::Performance;
        } else if (start_dlss == "ultra") {
            studio.render_controls.upscale_quality = renderer::UpscaleQuality::UltraPerformance;
        } else {
            studio.render_controls.upscale_quality = renderer::UpscaleQuality::Quality;
        }
    } else if (start_dlss.empty() && !no_taa) {
        studio.render_controls.upscaler = smart.upscaler;
        studio.render_controls.upscale_quality = smart.upscale_quality;
        studio.render_controls.anti_aliasing = smart.aa;
        if (!smart.enable_rt) {
            studio.render_controls.ray_tracing = false;
        }
    }

    // ---- targets: painted steel poppers on wooden posts down the street and on the slope
    std::vector<Target> targets;
    for (const auto& [x, z] : std::initializer_list<std::pair<f32, f32>>{
             {-1.0f, -6.0f}, {1.4f, -11.0f}, {-0.6f, -17.5f}, {1.8f, -24.0f}, {-1.6f, -30.0f}, {0.4f, -36.0f},
             {-14.0f, -58.0f}, {9.0f, -66.0f}}) {
        Target t;
        t.base = {x, village::terrain_height(x, z), z};
        t.yaw = std::atan2(0.5f - x, 9.0f - z); // face the spawn point
        targets.push_back(t);
    }
    renderer::PbrMaterial steel;
    steel.base_color_factor = {0.80f, 0.78f, 0.70f, 1.0f};
    steel.metallic = 0.15f;
    steel.roughness = 0.55f;
    const renderer::MaterialId steel_mat = world.add_material(steel);
    renderer::PbrMaterial post_wood;
    post_wood.base_color_factor = {0.30f, 0.20f, 0.12f, 1.0f};
    post_wood.metallic = 0.0f;
    post_wood.roughness = 0.8f;
    const renderer::MaterialId post_mat = world.add_material(post_wood);
    MeshData plate_mesh;
    renderer::append(plate_mesh, renderer::make_cylinder(28, kPlateRadius, kPlateRadius, 0.02f),
                     math::translate({0, kPlateHeight, -0.01f}) * math::rotate({1, 0, 0}, math::kPi * 0.5f));
    renderer::append(plate_mesh, renderer::make_cube(1.0f),
                     math::translate({0, (kPlateHeight - kPlateRadius) * 0.5f, -0.02f}) *
                         math::scale({0.09f, kPlateHeight - kPlateRadius, 0.02f}));
    MeshData post_mesh;
    renderer::append(post_mesh, renderer::make_cube(1.0f),
                     math::translate({0, 0.03f, 0}) * math::scale({0.5f, 0.06f, 0.35f}));
    const renderer::MeshId plate_id = world.upload(plate_mesh);
    const renderer::MeshId base_id = world.upload(post_mesh);

    // ---- particles share one small mesh
    MeshData chip_mesh = renderer::make_cube(1.0f);
    const renderer::MeshId chip_id = world.upload(chip_mesh);
    renderer::PbrMaterial dust;
    dust.base_color_factor = {0.45f, 0.36f, 0.26f, 1.0f};
    dust.metallic = 0.0f;
    const renderer::MaterialId dust_mat = world.add_material(dust);
    renderer::PbrMaterial spark;
    spark.base_color_factor = {0.0f, 0.0f, 0.0f, 1.0f};
    spark.metallic = 0.0f;
    spark.emissive_factor = {9.0f, 4.5f, 1.2f};
    const renderer::MaterialId spark_mat = world.add_material(spark);

    // ---- viewmodel: hands + AK
    const guerrilla::ViewmodelAssets vm = guerrilla::build_ak_viewmodel();
    std::array<renderer::MaterialId, static_cast<usize>(guerrilla::ViewMaterial::Count)> vm_materials{};
    for (usize i = 0; i < vm_materials.size(); ++i) {
        const auto& tex = vm.textures[i];
        const auto& fac = vm.factors[i];
        const bool flash = i == static_cast<usize>(guerrilla::ViewMaterial::Flash);
        renderer::PbrMaterial m;
        m.base_color = world.upload_texture(tex.base_color, true);
        m.metallic_roughness = world.upload_texture(tex.metallic_roughness, false);
        m.normal = world.upload_texture(tex.normal, false);
        m.metallic = fac.metallic;
        m.roughness = fac.roughness;
        m.emissive_factor = fac.emissive;
        m.double_sided = fac.double_sided;
        if (flash) {
            // The flash texture doubles as emission; its alpha cuts the star shape.
            m.emissive = m.base_color;
            m.base_color_factor = {0.0f, 0.0f, 0.0f, 1.0f};
            m.alpha_cutoff = 0.08f;
        }
        vm_materials[i] = world.add_material(m);
    }
    struct VmPart {
        renderer::MeshId mesh;
        renderer::MaterialId material;
        bool two_sided;
    };
    auto upload_pieces = [&](const std::vector<guerrilla::ViewPiece>& pieces) {
        std::vector<VmPart> parts;
        for (const auto& p : pieces) {
            const usize mi = static_cast<usize>(p.material);
            parts.push_back({world.upload(p.mesh), vm_materials[mi], vm.factors[mi].double_sided});
        }
        return parts;
    };
    const std::vector<VmPart> vm_weapon = upload_pieces(vm.weapon);
    const std::vector<VmPart> vm_mag = upload_pieces(vm.magazine);
    const std::vector<VmPart> vm_right = upload_pieces(vm.right_hand);
    const std::vector<VmPart> vm_left = upload_pieces(vm.left_hand);
    const std::vector<VmPart> vm_flash = upload_pieces(vm.flash);

    // Load seamless 4-channel photographic sea foam atlas for Ocean / Coastal / Pool water!
    {
        for (const std::filesystem::path& fp :
             {std::filesystem::path("assets/textures/ocean_foam_rgba.png"),
              std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "textures/ocean_foam_rgba.png"}) {
            std::error_code ec;
            if (std::filesystem::exists(fp, ec)) {
                renderer::ImageData foam_img;
                if (renderer::load_image_file(fp.string(), foam_img)) {
                    const rhi::TextureHandle th = world.upload_texture(foam_img, /*srgb=*/false, /*is_normal=*/false);
                    if (th.valid()) {
                        world.set_water_foam_texture(th);
                        NOVA_INFO("Guerrilla", "loaded photographic ocean foam atlas {} ({}x{})", fp.string(),
                                  foam_img.width, foam_img.height);
                    }
                }
                break;
            }
        }
    }

    // Animated arms + AK-74M rig (glTF); the procedural rifle stays as a fallback.
    std::unique_ptr<guerrilla::RigViewmodel> rig;
    if (!procedural_viewmodel) {
        if (viewmodel_path.empty()) {
            for (const std::filesystem::path& p :
                 {std::filesystem::path("assets/viewmodels/fps_ak74m.glb"),
                  std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "viewmodels/fps_ak74m.glb"}) {
                if (std::filesystem::exists(p)) {
                    viewmodel_path = p.string();
                    break;
                }
            }
        }
        if (!viewmodel_path.empty()) {
            std::string error;
            rig = guerrilla::RigViewmodel::load(viewmodel_path, world, &error);
            if (rig) {
                NOVA_INFO("Guerrilla", "viewmodel {}: {} triangles, skinned + animated", viewmodel_path,
                          rig->triangle_count());
            } else {
                NOVA_WARN("Guerrilla", "could not use viewmodel {} ({}); using the procedural rifle", viewmodel_path,
                          error);
            }
        }
    }
    NOVA_INFO("Guerrilla", "level + viewmodel ready in {:.0f} ms | quality {} (render scale {:.2f}, shadows {})",
              build_timer.elapsed_ms(), quality_name, quality->render_scale, quality->shadow_map);

    // ---- player
    renderer::Camera camera;
    camera.fov_y = math::radians(68.0f);
    camera.z_near = 0.02f;
    camera.z_far = 2000.0f;
    Vec3 feet{0.5f, village::terrain_height(0.5f, 9.0f), 9.0f};
    Vec3 velocity{0, 0, 0};
    f32 yaw = math::radians(-90.0f); // looking down the street (-Z)
    f32 pitch = math::radians(0.5f);
    if (has_cam_override) {
        feet = {cam_pos_override.x, village::terrain_height(cam_pos_override.x, cam_pos_override.z) + cam_pos_override.y,
                cam_pos_override.z};
        yaw = math::radians(cam_yaw_deg);
        pitch = math::radians(cam_pitch_deg);
    }
    bool grounded = true;
    constexpr f32 kGravity = 9.81f;

    // ---- weapon state
    constexpr int kMagSize = 30;
    constexpr f32 kFireInterval = 60.0f / 600.0f; // 600 rounds per minute
    f32 reload_duration = 2.3f; // procedural viewmodel; the rig uses its reload clip lengths
    int ammo = kMagSize;
    f32 fire_cooldown = 0.0f;
    f32 reload_timer = -1.0f; // < 0: not reloading
    f32 flash_timer = 0.0f;
    bool ai_noise_shot = false; // the player fired last frame: Smart AI pawns hear it
    std::vector<gameplay::AiShot> ai_shots;
    f32 flash_roll = 0.0f;
    f32 ads = 0.0f;           // 0 hip .. 1 aiming down sights
    f32 kick = 0.0f;          // visual recoil (decays)
    f32 recoil_pitch = 0.0f;  // camera recoil still to be recovered
    Vec3 sway{0, 0, 0};
    f32 bob_phase = 0.0f;
    f32 bob_amount = 0.0f;
    f32 sprint_blend = 0.0f;
    int shots_fired = 0, hits = 0;
    Rng rng{0x9E3779B9u};

    // ---- AAA Procedural Camera Shake (2nd-Order Damped Springs + Trauma) & Smooth Dynamic Zoom! ----
    struct ProCameraDynamics {
        // Rotational spring state (degrees: x=pitch, y=yaw, z=roll)
        Vec3 rot_pos{0.0f, 0.0f, 0.0f};
        Vec3 rot_vel{0.0f, 0.0f, 0.0f};
        // Translational punch spring (meters: x=right, y=up, z=back)
        Vec3 tr_pos{0.0f, 0.0f, 0.0f};
        Vec3 tr_vel{0.0f, 0.0f, 0.0f};
        // Micro-vibration trauma [0..1] + time phase
        f32 trauma = 0.0f;
        f32 time_sec = 0.0f;
        f32 roll_flip = 1.0f;
        // Smooth Dynamic Zoom (critically-damped FOV + shot FOV recoil punch)
        f32 smooth_fov_deg = 68.0f;
        f32 fov_vel = 0.0f;
        f32 fov_kick_deg = 0.0f;
        f32 fov_kick_vel = 0.0f;
        bool fov_initialized = false;
        // Reload choreography stage tracking (0=none, 1=mag-out, 2=mag-in, 3=bolt-rack)
        int reload_stage = 0;
        bool reload_empty = false;

        void reset() noexcept {
            rot_pos = {}; rot_vel = {};
            tr_pos = {}; tr_vel = {};
            trauma = 0.0f;
            fov_kick_deg = 0.0f; fov_kick_vel = 0.0f;
            fov_initialized = false;
            reload_stage = 0;
        }

        void add_impulse(const Vec3& rot_deg_vel, const Vec3& tr_m_vel, f32 add_trauma, f32 add_fov_kick = 0.0f) noexcept {
            rot_vel += rot_deg_vel;
            tr_vel += tr_m_vel;
            trauma = std::min(1.0f, trauma + add_trauma);
            fov_kick_vel += add_fov_kick;
        }

        void on_shoot(f32 ads_k, Rng& r) noexcept {
            roll_flip = -roll_flip;
            const f32 damp = math::lerp(1.0f, 0.56f, ads_k); // Tighter, more controlled when ADS!
            const f32 pitch_k = r.range(18.0f, 26.0f) * damp;
            const f32 yaw_k   = r.range(-9.0f, 10.0f) * damp;
            const f32 roll_k  = (roll_flip * r.range(14.0f, 22.0f) + r.range(-4.0f, 4.0f)) * damp;
            add_impulse({pitch_k, yaw_k, roll_k},
                        {r.range(-0.04f, 0.04f) * damp, 0.05f * damp, -0.34f * damp},
                        0.32f * damp,
                        16.0f * math::lerp(1.0f, 0.55f, ads_k));
        }

        void on_reload_start(bool is_empty) noexcept {
            reload_stage = 0;
            reload_empty = is_empty;
            // Subtle weapon-tilt preparation dip
            add_impulse({-6.0f, 3.5f, -10.0f}, {0.02f, -0.05f, 0.0f}, 0.08f);
        }

        void tick_reload(f32 t, f32 dur) noexcept {
            if (t < 0.0f || dur <= 0.1f) { reload_stage = 0; return; }
            const f32 u = t / dur;
            if (reload_stage < 1 && u >= 0.18f) {
                // Stage 1: Mag release & pull-out tug
                reload_stage = 1;
                add_impulse({-14.0f, -6.5f, -20.0f}, {-0.04f, -0.10f, 0.04f}, 0.18f, 3.5f);
            }
            if (reload_stage < 2 && u >= 0.52f) {
                // Stage 2: Mag insertion SLAM!
                reload_stage = 2;
                add_impulse({24.0f, 8.0f, 26.0f}, {0.03f, 0.14f, -0.12f}, 0.38f, 9.0f);
            }
            if (reload_stage < 3 && u >= 0.78f) {
                // Stage 3: Bolt rack / charging handle snap!
                reload_stage = 3;
                const f32 mult = reload_empty ? 1.25f : 0.78f;
                add_impulse({10.0f * mult, -10.0f * mult, -28.0f * mult},
                            {-0.06f * mult, 0.04f * mult, -0.22f * mult},
                            0.34f * mult, 8.5f * mult);
            }
        }

        void on_throw(bool super_heavy) noexcept {
            const f32 m = super_heavy ? 1.45f : 0.95f;
            add_impulse({-16.0f * m, 5.0f * m, -18.0f * m}, {0.0f, -0.08f * m, 0.18f * m}, 0.34f * m, 11.0f * m);
        }

        void update_and_apply(f32 dt, renderer::Camera& cam, const Vec3& fwd, const Vec3& rgt, const Vec3& upv,
                              f32 base_fov_deg, f32 ads_k, f32 horiz_speed, bool sprinting) noexcept {
            const f32 safe_dt = std::clamp(dt, 0.0005f, 0.033f);
            time_sec += safe_dt;

            // 1) Damped harmonic springs for rotational & translational camera shake
            constexpr f32 kRotStiff = 230.0f, kRotDamp = 21.0f;
            constexpr f32 kTrStiff  = 260.0f, kTrDamp  = 24.0f;
            rot_vel += (-rot_pos * kRotStiff - rot_vel * kRotDamp) * safe_dt;
            rot_pos += rot_vel * safe_dt;
            tr_vel  += (-tr_pos * kTrStiff - tr_vel * kTrDamp) * safe_dt;
            tr_pos  += tr_vel * safe_dt;

            // High-frequency camera shudder disabled (zero camera vibration)
            trauma = 0.0f;
            const f32 total_pitch = math::radians(std::clamp(rot_pos.x, -6.5f, 6.5f));
            const f32 total_yaw   = math::radians(std::clamp(rot_pos.y, -5.0f, 5.0f));
            const f32 total_roll  = math::radians(std::clamp(rot_pos.z, -8.0f, 8.0f));

            // Apply translational recoil punch + rotational shake cleanly to camera basis
            const Vec3 pos_off = rgt * tr_pos.x + upv * tr_pos.y + fwd * tr_pos.z;
            const Vec3 shook_fwd = math::normalize(fwd + upv * std::tan(total_pitch) + rgt * std::tan(total_yaw));
            const Vec3 shook_rgt = math::normalize(math::cross(shook_fwd, upv));
            const Vec3 base_up   = math::normalize(math::cross(shook_rgt, shook_fwd));
            const Vec3 shook_up  = math::normalize(base_up * std::cos(total_roll) + shook_rgt * std::sin(total_roll));

            cam.position += pos_off;
            cam.target = cam.position + shook_fwd;
            cam.up = shook_up;

            // 2) Smooth Dynamic Zoom (Critically-damped ADS Zoom + Speed/Sprint FOV + Shot FOV Recoil Kick!)
            const f32 ads_eased = ads_k * ads_k * (3.0f - 2.0f * ads_k); // Smoothstep S-curve
            const f32 speed_k = std::clamp((horiz_speed - 3.2f) / 5.5f, 0.0f, 1.0f);
            const f32 sprint_fov_boost = (sprinting ? 7.5f : 3.2f) * speed_k * (1.0f - ads_eased);
            const f32 target_fov = math::lerp(base_fov_deg + sprint_fov_boost, base_fov_deg * 0.68f, ads_eased);

            if (!fov_initialized) {
                smooth_fov_deg = target_fov;
                fov_vel = 0.0f;
                fov_initialized = true;
            } else {
                // Critically-damped spring (omega = 16 rad/s -> silky, snappy, zero overshoot!)
                constexpr f32 kOmega = 16.0f;
                const f32 f_acc = (target_fov - smooth_fov_deg) * (kOmega * kOmega) - 2.0f * kOmega * fov_vel;
                fov_vel += f_acc * safe_dt;
                smooth_fov_deg += fov_vel * safe_dt;
            }
            // Spring-damped shot FOV micro-punch
            fov_kick_vel += (-fov_kick_deg * 280.0f - fov_kick_vel * 24.0f) * safe_dt;
            fov_kick_deg += fov_kick_vel * safe_dt;

            cam.fov_y = math::radians(std::clamp(smooth_fov_deg + std::clamp(fov_kick_deg, -1.5f, 2.5f), 22.0f, 108.0f));
        }
    } pro_cam{};
    std::vector<Particle> particles;
    f32 round_time = 0.0f;
    f32 reset_timer = -1.0f;

    auto spawn_impact = [&](const Vec3& p, const Vec3& n, bool metal) {
        const int count = metal ? 14 : 9;
        for (int i = 0; i < count; ++i) {
            Particle q;
            q.position = p + n * 0.02f;
            const Vec3 r{rng.range(-1, 1), rng.range(-1, 1), rng.range(-1, 1)};
            q.velocity = math::normalize(n * 1.4f + r) * (metal ? rng.range(3.0f, 7.0f) : rng.range(1.2f, 3.5f));
            q.spin_axis = math::normalize(r + Vec3{0.01f, 0.02f, 0.03f});
            q.size = metal ? rng.range(0.008f, 0.016f) : rng.range(0.015f, 0.04f);
            q.max_life = metal ? rng.range(0.25f, 0.5f) : rng.range(0.8f, 1.6f);
            q.spark = metal;
            particles.push_back(q);
        }
    };

    renderer::WorldSettings settings;
    // Golden-hour alpine sun nestled in the right mountain pass (casts dappled tree shadows + crisp crepuscular god-rays)
    settings.sun_direction = math::normalize(Vec3{0.58f, 0.24f, -0.78f});
    settings.sun_color = {1.0f, 0.76f, 0.48f};
    settings.sun_intensity = 3.65f;
    settings.sky_zenith = {0.022f, 0.135f, 0.56f};
    settings.sky_horizon = {0.26f, 0.50f, 0.82f};
    settings.ground_color = {0.46f, 0.36f, 0.25f};
    settings.ambient = 0.70f;
    settings.fog_density = 0.00016f;
    settings.fog_height_falloff = 0.020f;
    settings.exposure = 0.68f;
    settings.bloom = 0.15f;
    settings.saturation = 1.12f;
    settings.shadow_center = {0, 0, -10};
    settings.shadow_radius = 40.0f;
    settings.render_scale = render_scale_override > 0.0f ? render_scale_override : quality->render_scale;
    settings.ssao = quality->ssao;
    settings.bounce = std::max(quality->bounce, 0.64f);
    settings.point_light_range = 9.0f;

    bool prev_editor_mode = studio.editor_mode;
    // Raw Reference PT only converges while NOTHING changes; in Play the camera bob / weapon sway reset it every
    // frame (stuck at 1 SPP noise). Entering Play switches to real-time denoised PT once; Shift+F10 still works in
    // Play, and leaving Play restores the editor's choice.
    bool play_pt_prev = !studio.editor_mode;
    bool editor_pt_denoise = studio.render_controls.pt_denoise;
    bool rmb_flying = false;
    bool alt_orbiting = false;
    bool mmb_orbiting = false;
    bool mmb_zooming = false;
    bool alt_mmb_flick = false;
    f32 alt_mmb_accum_x = 0.0f;
    f32 alt_mmb_accum_y = 0.0f;
    Vec3 orbit_pivot{0.0f, 0.0f, 0.0f};
    f32 orbit_dist = 5.0f;
    f32 orbit_pan_r = 0.0f;
    f32 orbit_pan_u = 0.0f;
    f32 orbit_yaw_vel = 0.0f;
    f32 orbit_pitch_vel = 0.0f;
    bool mmb_panning = false;
    bool has_saved_free_cam = false;
    Vec3 saved_free_cam_pos{0.0f, 3.0f, 8.0f};
    f32 saved_free_cam_yaw = math::radians(-90.0f);
    f32 saved_free_cam_pitch = math::radians(-10.0f);
    bool last_ortho_active = false;
    Vec3 editor_cam_pos{0.4f, village::terrain_height(0.4f, 9.2f) + 2.05f, 9.2f};
    f32 editor_yaw = math::radians(-90.0f);
    f32 editor_pitch = math::radians(-6.0f);
    int last_piloted_cam_ent = -1;
    if (!headless) {
        window->set_mouse_captured(!studio.editor_mode);
    }
    platform::Input input;
    FrameStats cpu_stats;
    FrameStats gpu_stats;
    Stopwatch frame_timer;
    Stopwatch title_timer;
    Stopwatch prof_log_timer;
    bool show_gpu_profiler = false; // starts closed; toggle with F3
    // ---- NOVA-WebUI: Zero-Code HTML-to-Atlas Game Menu, Settings & Controls Runtime (F8 to toggle!)
    struct UserControls {
        f32 mouse_sens = 1.0f;
        bool invert_y = false;
        platform::Key forward = platform::Key::W;
        platform::Key backward = platform::Key::S;
        platform::Key left = platform::Key::A;
        platform::Key right = platform::Key::D;
        platform::Key jump = platform::Key::Space;
        platform::Key sprint = platform::Key::LeftShift;
    } user_ctrl;

    renderer::WebUiRuntime web_ui;
    renderer::WebUiBindings web_ui_bindings;
    // Game HUD (assets/ui/hud.html): drawn over Play mode, never takes input; Blueprint "Show / Hide UI Panel"
    // nodes open its panels and data-nova-text / data-nova-bar read pawn.* and bp.<Variable> live.
    renderer::WebUiRuntime hud_ui;
    bool hud_was_playing = false;
    const std::filesystem::path user_settings_path = "nova_user_settings.json";
    const std::filesystem::path webbake_script = [&]() {
        for (const std::filesystem::path& p :
             {std::filesystem::path("tools/nova_webbake.py"),
              std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR).parent_path() / "tools/nova_webbake.py"}) {
            std::error_code ec;
            if (std::filesystem::exists(p, ec)) return p;
        }
        return std::filesystem::path("tools/nova_webbake.py");
    }();
    {
        // Register ALL Engine Settings, Controls, Readouts & Commands ONCE -> ZERO C++ needed in HTML!
        web_ui_bindings.bind_bool("rt.enabled",
                                  [&]() { return studio.render_controls.ray_tracing; },
                                  [&](bool v) { studio.render_controls.ray_tracing = v; });
        web_ui_bindings.bind_bool("rt.pure",
                                  [&]() { return studio.render_controls.pure_rt; },
                                  [&](bool v) { studio.render_controls.pure_rt = v; });
        web_ui_bindings.bind_bool("rt.pathtrace",
                                  [&]() { return studio.render_controls.path_tracing; },
                                  [&](bool v) {
                                      studio.render_controls.path_tracing = v;
                                      if (v) studio.render_controls.ray_tracing = true;
                                  });
        web_ui_bindings.bind_choice("render.aa", {"OFF", "FXAA", "TAA", "TAA HQ"},
                                    [&]() { return static_cast<int>(studio.render_controls.anti_aliasing); },
                                    [&](int idx) { studio.render_controls.anti_aliasing = static_cast<renderer::AntiAliasing>(idx); });
        web_ui_bindings.bind_choice("render.upscaler", {"OFF", "NOVA TSR", "AI UPSCALER"},
                                    [&]() { return static_cast<int>(studio.render_controls.upscaler); },
                                    [&](int idx) { studio.render_controls.upscaler = static_cast<renderer::Upscaler>(idx); });
        web_ui_bindings.bind_float("camera.fov", 45.0f, 105.0f, 1.0f, "%.0f°",
                                   [&]() { return studio.pawn_system().state.camera.fov_y_deg; },
                                   [&](f32 v) { studio.pawn_system().state.camera.fov_y_deg = v; });
        web_ui_bindings.bind_float("camera.exposure", 0.25f, 2.50f, 0.05f, "%.2f",
                                   [&]() { return studio.sky.exposure; },
                                   [&](f32 v) { studio.sky.exposure = v; });
        web_ui_bindings.bind_bool("ocean.enabled",
                                  [&]() { return studio.gpu_ocean_enabled_; },
                                  [&](bool v) { studio.gpu_ocean_enabled_ = v; });
        web_ui_bindings.bind_float("ocean.wind_speed", 2.0f, 28.0f, 0.5f, "%.1f m/s",
                                   [&]() { return studio.studio_ocean_params_.wind_speed; },
                                   [&](f32 v) { studio.studio_ocean_params_.wind_speed = v; });
        web_ui_bindings.bind_bool("ui.transparent_bg",
                                  [&]() { return web_ui.transparent_3d_bg; },
                                  [&](bool v) { web_ui.transparent_3d_bg = v; });

        // Live Controls & Click-to-Rebind Keys
        web_ui_bindings.bind_float("controls.sensitivity", 0.2f, 3.0f, 0.05f, "%.2fx",
                                   [&]() { return user_ctrl.mouse_sens; },
                                   [&](f32 v) { user_ctrl.mouse_sens = v; });
        web_ui_bindings.bind_bool("controls.invert_y",
                                  [&]() { return user_ctrl.invert_y; },
                                  [&](bool v) { user_ctrl.invert_y = v; });
        web_ui_bindings.bind_key("controls.forward",  [&]() { return user_ctrl.forward;  }, [&](platform::Key k) { user_ctrl.forward  = k; });
        web_ui_bindings.bind_key("controls.backward", [&]() { return user_ctrl.backward; }, [&](platform::Key k) { user_ctrl.backward = k; });
        web_ui_bindings.bind_key("controls.left",     [&]() { return user_ctrl.left;     }, [&](platform::Key k) { user_ctrl.left     = k; });
        web_ui_bindings.bind_key("controls.right",    [&]() { return user_ctrl.right;    }, [&](platform::Key k) { user_ctrl.right    = k; });
        web_ui_bindings.bind_key("controls.jump",     [&]() { return user_ctrl.jump;     }, [&](platform::Key k) { user_ctrl.jump     = k; });
        web_ui_bindings.bind_key("controls.sprint",   [&]() { return user_ctrl.sprint;   }, [&](platform::Key k) { user_ctrl.sprint   = k; });

        // Live HUD Telemetry Readouts
        web_ui_bindings.bind_text("stats.perf", [&]() {
            const auto cs = cpu_stats.summarize();
            const auto gs = gpu_stats.summarize();
            return std::format("{:.0f} FPS  ·  GPU {:.1f} MS", cs.avg_fps, gs.avg_ms);
        });
        web_ui_bindings.bind_text("ashfall.enemies", [&]() {
            return std::format("{}", studio.ai_alive_count());
        });
        web_ui_bindings.bind_text("ashfall.stance", [&]() {
            return studio.pawn_system().has_melee_combat() ? std::string("BLADE OF CHAOS") : std::string("WARDEN");
        });

        // Zero-Code HTML Commands (data-nova-cmd="...")
        web_ui_bindings.bind_cmd("play", [&](std::string_view) {
            web_ui.set_visible(false);
            studio.project_hub = false;
            studio.exit_mesh_edit_mode();
            if (standalone_game_mode) studio.play_fullscreen = true;
            studio.enter_play_mode();
            (void)studio.game_resume(); // back from the main menu opened over a paused game
        });
        web_ui_bindings.bind_cmd("editor", [&](std::string_view) {
            if (standalone_game_mode) return;
            web_ui.set_visible(false);
            studio.project_hub = false;
            if (!studio.editor_mode) studio.stop_play_mode(world);
        });
        web_ui_bindings.bind_cmd("quit", [&](std::string_view) {
            (void)web_ui_bindings.save_json(user_settings_path.string());
            window->request_close();
        });
        web_ui_bindings.bind_cmd("save_settings", [&](std::string_view) {
            if (web_ui_bindings.save_json(user_settings_path.string())) {
                studio.toast("Settings & Keybinds saved -> nova_user_settings.json");
            }
        });
        web_ui_bindings.bind_cmd("reset_controls", [&](std::string_view) {
            user_ctrl = UserControls{};
            studio.toast("Controls reset to defaults (WASD / Space / LShift)");
        });
        web_ui_bindings.bind_cmd("rebake_html", [&](std::string_view) {
            std::string hp = web_ui.source_html_path;
            if (hp.empty()) {
                hp = (std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "ui/ww2_main_menu.html").string();
            }
            if (web_ui.bake_and_load_html(*device, hp, webbake_script.string(), false)) {
                studio.toast("Hot-Rebaked HTML UI -> " + web_ui.status_message);
            } else {
                studio.toast("HTML Re-Bake failed: " + web_ui.status_message);
            }
        });
        web_ui_bindings.bind_cmd("scene", [&](std::string_view arg) {
            studio.project_hub = false;
            if (arg == "village") {
                studio.load_village_scene(world);
            } else if (arg == "showcase") {
                studio.load_tech_showcase_demo(world);
            } else if (arg == "clay") {
                studio.load_clay_gi_scene(world);
            } else if (arg == "ocean") {
                studio.create_new_scene(world, true);
                studio.set_gpu_water_enabled(true, false);
            }
            web_ui.set_visible(false);
            studio.toast("Loaded sector: " + std::string(arg));
        });

        // Auto-load baked HTML Menu (Standalone Export manifest -> custom --menu-html -> default ww2_main_menu)
        if (standalone_game_mode && !standalone_cfg.menu_ui.empty()) {
            const std::filesystem::path sm_p = standalone_root / standalone_cfg.assets_root / standalone_cfg.menu_ui;
            std::error_code sm_ec;
            if (std::filesystem::exists(sm_p, sm_ec) && web_ui.load(*device, sm_p.string())) {
                NOVA_INFO("WebUI", "Standalone Menu loaded: {}", web_ui.status_message);
            }
        }
        if (!web_ui.loaded() && !custom_menu_html.empty()) {
            (void)web_ui.bake_and_load_html(*device, custom_menu_html, webbake_script.string(), false);
        } else if (!web_ui.loaded()) {
            for (const std::filesystem::path& mp :
                 {std::filesystem::path("assets/ui/ww2_main_menu.nui.json"),
                  std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "ui/ww2_main_menu.nui.json"}) {
                std::error_code ec;
                // The .html was edited after the last bake -> re-bake so the menu matches the source.
                const std::filesystem::path src_html = mp.parent_path() / "ww2_main_menu.html";
                std::error_code h1, h2, h3;
                if (!headless && std::filesystem::exists(mp, ec) && std::filesystem::exists(src_html, h1) &&
                    std::filesystem::last_write_time(src_html, h2) > std::filesystem::last_write_time(mp, h3) &&
                    web_ui.bake_and_load_html(*device, src_html.string(), webbake_script.string(), false)) {
                    NOVA_INFO("WebUI", "Re-baked {}", web_ui.status_message);
                    break;
                }
                if (std::filesystem::exists(mp, ec) && web_ui.load(*device, mp.string())) {
                    NOVA_INFO("WebUI", "Loaded {}", web_ui.status_message);
                    break;
                }
            }
        }
        {
            // Command-line render overrides (--pathtrace, --dlss, --no-taa, --no-rt, --nextgen-pt) must win over the
            // saved user settings, otherwise A/B captures silently render the saved mode instead.
            const bool cli_render = start_pathtrace || start_nextgen_pt || !start_dlss.empty() || no_taa || no_rt;
            const auto cli_controls = studio.render_controls;
            (void)web_ui_bindings.load_json(user_settings_path.string());
            if (cli_render) studio.render_controls = cli_controls;
        }
        web_ui.on_sfx = [&](renderer::WebUiRuntime::SfxEvent ev) {
            if (!headless) studio.play_ui_sfx(static_cast<int>(ev));
        };
        if ((start_web_menu || (standalone_game_mode && !standalone_cfg.menu_ui.empty() && !headless)) && web_ui.loaded()) {
            studio.project_hub = false;
            web_ui.set_visible(true);
        }
        // The exported game's built-in pause / end menu offers "Main Menu" when the game has one (Phase H.2).
        studio.game_has_main_menu = standalone_game_mode && !standalone_cfg.menu_ui.empty() && web_ui.loaded();

        // ---- Gameplay <-> HTML bridge -------------------------------------------------------------------
        // Any data-nova-text / data-nova-bar id not bound above is asked from the Pawn:
        //   pawn.health / pawn.stamina / pawn.speed / pawn.view / pawn.health01 ... and bp.<Blueprint variable>
        // Level variables of the actor rules (SetVar / AddVar): var.<name>, e.g. data-nova-text="var.keys".
        // Game flow (Phase H.1): game.lives / game.time / game.state / game.checkpoint / game.deaths / game.level /
        // game.message (text) and game.lives / game.lives01 / game.time / game.deaths (bars).
        web_ui_bindings.text_resolver = [&](std::string_view id, std::string& out) {
            if (auto it = studio.game_ui_studio_.input_vars.find(std::string(id));
                it != studio.game_ui_studio_.input_vars.end()) {
                out = it->second;
                return true;
            }
            return studio.game_flow_ui_text(id, out) || studio.audio_ui_text(id, out) || studio.level_var_ui_text(id, out) ||
                   studio.pawn_system().ui_text(id, out);
        };
        web_ui_bindings.string_setter = [&](std::string_view id, std::string_view val) {
            if (id.empty()) return false;
            studio.game_ui_studio_.input_vars[std::string(id)] = std::string(val);
            return true;
        };
        web_ui_bindings.value_resolver = [&](std::string_view id, f32& out) {
            return studio.game_flow_ui_value(id, out) || studio.audio_ui_value(id, out) || studio.level_var_ui_value(id, out) ||
                   studio.pawn_system().ui_value(id, out);
        };
        web_ui_bindings.image_resolver = [&](std::string_view id, std::string& out) {
            return studio.resolve_game_ui_dynamic_image(id, out);
        };
        web_ui_bindings.list_resolver = [&](std::string_view id, std::vector<renderer::WebUiBindings::ListItem>& out) {
            auto it = studio.game_ui_studio_.dynamic_lists.find(std::string(id));
            if (it == studio.game_ui_studio_.dynamic_lists.end()) return false;
            out = it->second;
            return true;
        };
        web_ui_bindings.list_click_handler = [&](std::string_view id, int idx, const renderer::WebUiBindings::ListItem& item) {
            auto it = studio.game_ui_studio_.dynamic_lists.find(std::string(id));
            if (it != studio.game_ui_studio_.dynamic_lists.end()) {
                for (int k = 0; k < static_cast<int>(it->second.size()); ++k) {
                    it->second[static_cast<usize>(k)].selected = (k == idx);
                }
            }
            if (!item.id.empty()) {
                studio.pawn_system().queue_ui_command(std::string("ItemClick:") + item.id);
            }
        };
        web_ui_bindings.list_swap_handler = [&](std::string_view id, int from_idx, int to_idx) {
            auto it = studio.game_ui_studio_.dynamic_lists.find(std::string(id));
            if (it == studio.game_ui_studio_.dynamic_lists.end()) return;
            auto& vec = it->second;
            if (from_idx >= 0 && to_idx >= 0 && from_idx < static_cast<int>(vec.size()) &&
                to_idx < static_cast<int>(vec.size()) && from_idx != to_idx) {
                std::swap(vec[static_cast<usize>(from_idx)], vec[static_cast<usize>(to_idx)]);
            }
        };
        // data-nova-cmd="bp:OpenGate" fires the Blueprint "On UI Command" node named OpenGate (next Pawn tick)
        web_ui_bindings.bind_cmd("bp", [&](std::string_view arg) {
            if (!arg.empty()) studio.pawn_system().queue_ui_command(arg);
        });
        // Phase H.1 game flow from HTML menus / HUD buttons: data-nova-cmd="pause", "save_game:slot2", "load_level:Level2" ...
        web_ui_bindings.bind_cmd("pause", [&](std::string_view) { (void)studio.game_pause(); });
        web_ui_bindings.bind_cmd("resume", [&](std::string_view) {
            web_ui.set_visible(false);
            (void)studio.game_resume();
        });
        web_ui_bindings.bind_cmd("toggle_pause", [&](std::string_view) { (void)studio.game_toggle_pause(); });
        web_ui_bindings.bind_cmd("save_game", [&](std::string_view slot) { (void)studio.game_save(slot); });
        web_ui_bindings.bind_cmd("load_game", [&](std::string_view slot) {
            if (studio.game_load(slot)) web_ui.set_visible(false);
        });
        web_ui_bindings.bind_cmd("restart_level", [&](std::string_view) {
            web_ui.set_visible(false);
            studio.game_request_restart();
        });
        web_ui_bindings.bind_cmd("retry", [&](std::string_view) {
            web_ui.set_visible(false);
            studio.game_retry();
        });
        web_ui_bindings.bind_cmd("checkpoint", [&](std::string_view) {
            web_ui.set_visible(false);
            studio.game_respawn_at_checkpoint();
        });
        web_ui_bindings.bind_cmd("load_level", [&](std::string_view level_name) {
            web_ui.set_visible(false);
            studio.game_request_level(level_name);
        });
        // Phase I.1 music & mixer: data-nova-cmd="music:Music/theme.ogg" (empty = the level's music), "stop_music",
        // "volume:music:0.5", "mute:sfx", "unmute:sfx"; sliders data-nova-bind="audio.master" / "audio.music" ...
        // and toggles "audio.music_muted" (saved with the player settings and in Saves/audio_settings.json).
        web_ui_bindings.bind_cmd("music", [&](std::string_view path) { (void)studio.music_play(path); });
        web_ui_bindings.bind_cmd("stop_music", [&](std::string_view) { studio.music_stop(); });
        web_ui_bindings.bind_cmd("volume", [&](std::string_view arg) {
            const usize c = arg.find(':');
            if (c == std::string_view::npos) return;
            const std::string v(arg.substr(c + 1));
            (void)studio.mixer_set_volume(arg.substr(0, c), std::strtof(v.c_str(), nullptr));
        });
        web_ui_bindings.bind_cmd("mute", [&](std::string_view bus) { (void)studio.mixer_set_muted(bus, true); });
        web_ui_bindings.bind_cmd("unmute", [&](std::string_view bus) { (void)studio.mixer_set_muted(bus, false); });
        for (const char* bus : {"master", "sfx", "music", "voice", "ambient", "ui"}) {
            const std::string b(bus);
            web_ui_bindings.bind_float("audio." + b, 0.0f, 1.0f, 0.05f, "%.2f",
                                       [&studio, b]() { f32 v = 1.0f; (void)studio.mixer_get_volume(b, v); return v; },
                                       [&studio, b](f32 v) { (void)studio.mixer_set_volume(b, v); });
            web_ui_bindings.bind_bool("audio." + b + "_muted",
                                      [&studio, b]() { return studio.mixer_muted(b); },
                                      [&studio, b](bool m) { (void)studio.mixer_set_muted(b, m); });
        }

        // Phase H.2 main menu / HUD menus: New Game, Continue (newest save), Main Menu, Quit Game.
        web_ui_bindings.bind_cmd("new_game", [&](std::string_view) {
            web_ui.set_visible(false);
            studio.project_hub = false;
            if (studio.editor_mode) {
                studio.exit_mesh_edit_mode();
                if (standalone_game_mode) studio.play_fullscreen = true;
                studio.enter_play_mode();
            } else {
                studio.game_new_game();
            }
        });
        web_ui_bindings.bind_cmd("continue", [&](std::string_view) {
            studio.project_hub = false;
            if (studio.editor_mode) {
                studio.exit_mesh_edit_mode();
                if (standalone_game_mode) studio.play_fullscreen = true;
                studio.enter_play_mode();
            }
            if (studio.game_continue()) web_ui.set_visible(false);
        });
        web_ui_bindings.bind_cmd("main_menu", [&](std::string_view) {
            if (!web_ui.loaded() || studio.editor_mode) return;
            (void)studio.game_pause();
            web_ui.reset_panels();
            web_ui.set_visible(true);
        });
        web_ui_bindings.bind_cmd("quit_game", [&](std::string_view) {
            if (standalone_game_mode) {
                window->request_close();
            } else if (!studio.editor_mode) {
                web_ui.set_visible(false);
                studio.stop_play_mode(world); // editor Play: "Quit" returns to the Studio
            }
        });

        // Load the HUD (Standalone Export manifest first, else re-bake hud.html when newer than hud.nui.json).
        hud_ui.hud_mode = true;
        if (standalone_game_mode && !standalone_cfg.hud_ui.empty()) {
            const std::filesystem::path sh_p = standalone_root / standalone_cfg.assets_root / standalone_cfg.hud_ui;
            std::error_code sh_ec;
            if (std::filesystem::exists(sh_p, sh_ec) && hud_ui.load(*device, sh_p.string())) {
                NOVA_INFO("WebUI", "Standalone HUD loaded: {}", hud_ui.status_message);
            }
        }
        if (!hud_ui.loaded()) for (const std::filesystem::path& dir :
             {std::filesystem::path("assets/ui"), std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "ui"}) {
            const std::filesystem::path html = dir / "hud.html";
            const std::filesystem::path manifest = dir / "hud.nui.json";
            std::error_code e1, e2;
            const bool have_html = std::filesystem::exists(html, e1);
            const bool have_manifest = std::filesystem::exists(manifest, e2);
            if (!have_html && !have_manifest) continue;
            bool stale = !have_manifest;
            if (have_html && have_manifest) {
                std::error_code t1, t2;
                stale = std::filesystem::last_write_time(html, t1) > std::filesystem::last_write_time(manifest, t2);
            }
            if (have_html && stale && !headless) {
                (void)hud_ui.bake_and_load_html(*device, html.string(), webbake_script.string(), true);
            }
            if (!hud_ui.loaded() && have_manifest) (void)hud_ui.load(*device, manifest.string());
            break;
        }
        NOVA_INFO("WebUI", "Game HUD: {}", hud_ui.loaded() ? hud_ui.status_message : std::string("none (add assets/ui/hud.html)"));
    }
    struct SmoothPass {
        std::string name;
        f64 ms = 0.0;
        u64 last_frame = 0;
    };
    std::vector<SmoothPass> smooth_passes;
    std::string current_window_title;
    f32 time = 3.0f;
    std::vector<WorldDrawItem> items;

    f64 zero_wait_boot_ms = 0.0;
    f32 boot_badge_timer = 12.0f;
    if (!headless) {
        splash.set_progress(1.0f, "NOVA Zero-Wait Boot Ready!");
        if (!window->is_maximized()) {
            window->toggle_maximize();
        }
        window->show();
        if (!window->is_maximized()) {
            window->toggle_maximize();
        }
        splash.close();
        zero_wait_boot_ms = boot_timer.elapsed_ms();
        const auto ign = world.rt_ignition_status();
        NOVA_INFO("Guerrilla", "NOVA ZERO-WAIT BOOT: interactive in {:.0f} ms (raster {:.0f} ms, PSO cache {}, RT {})",
                  zero_wait_boot_ms, ign.raster_compile_ms, ign.cache_hit ? "HIT" : "COLD",
                  ign.ready ? "READY" : (ign.compiling ? "ASYNC IGNITING" : "OFF"));
    }

