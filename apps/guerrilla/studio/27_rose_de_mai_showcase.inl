    // =========================================================================
    // 27. ROSE De mai — LUXURY RAY-TRACED PERFUME SHOWCASE TEMPLATE
    //
    // Faithful 1:1 recreation of rose_de_mai_showcase.html powered by NOVA Lumina RT:
    //   - Ground-Truth Path Tracer + DLSS Ray Reconstruction
    //   - Double-walled Crystal Glass (IOR 1.52 + Cauchy RGB Dispersion)
    //   - Live 120 Hz Sloshing Perfume Liquid (4 wave modes, ripples, meniscus, bubbles)
    //   - 6 Physical MegaLights Rect Studio Softboxes + 4 Lighting Modes
    //   - 4 Smooth Camera Presets + Cinematic Tour + 3D Volumetric Mist + Audio
    // =========================================================================

    void ensure_rose_showcase_resources(renderer::WorldRenderer& world) {
        if (rose_res_ready_) return;
        rose_res_ready_ = true;

        // Upload static luxury bottle & studio meshes
        m_rose_glass_         = world.upload(guerrilla::rose::make_rose_bottle_glass());
        m_rose_tube_          = world.upload(guerrilla::rose::make_rose_dip_tube());
        m_rose_collar_        = world.upload(guerrilla::rose::make_rose_collar());
        m_rose_atomizer_      = world.upload(guerrilla::rose::make_rose_atomizer());
        m_rose_cap_skirt_     = world.upload(guerrilla::rose::make_rose_cap_skirt());
        m_rose_cap_knurl_     = world.upload(guerrilla::rose::make_rose_cap_knurl());
        m_rose_cap_bevel_     = world.upload(guerrilla::rose::make_rose_cap_bevel());
        m_rose_cap_medallion_ = world.upload(guerrilla::rose::make_rose_cap_medallion());
        m_rose_label_         = world.upload(guerrilla::rose::make_rose_front_label());
        m_rose_cyc_           = world.upload(guerrilla::rose::make_studio_cyclorama());

        // Procedural OpenPBR materials
        {
            renderer::PbrMaterial pm{};
            pm.base_color_factor = {0.96f, 0.97f, 1.00f, 1.0f};
            pm.metallic = 1.0f;
            pm.roughness = 0.020f;
            mat_rose_chrome_ = world.add_material(pm);
        }
        {
            renderer::PbrMaterial pm{};
            pm.base_color_factor = {0.14f, 0.12f, 0.16f, 1.0f};
            pm.metallic = 1.0f;
            pm.roughness = 0.032f;
            mat_rose_gunmetal_ = world.add_material(pm);
        }
        {
            renderer::PbrMaterial pm{};
            pm.base_color_factor = {0.88f, 0.89f, 0.92f, 1.0f};
            pm.metallic = 1.0f;
            pm.roughness = 0.14f;
            mat_rose_atomizer_ = world.add_material(pm);
        }
        {
            const auto ks = guerrilla::rose::generate_knurl_textures(1024u, 256u);
            renderer::PbrMaterial pm{};
            pm.base_color = world.upload_texture(ks.base_color, true, false);
            pm.normal = world.upload_texture(ks.normal, false, true);
            pm.metallic_roughness = world.upload_texture(ks.metallic_roughness, false, false);
            pm.metallic = 1.0f;
            pm.roughness = 1.0f;
            pm.normal_scale = 1.25f;
            mat_rose_knurl_ = world.add_material(pm);
        }
        {
            const auto ms = guerrilla::rose::generate_medallion_textures(512u);
            renderer::PbrMaterial pm{};
            pm.base_color = world.upload_texture(ms.base_color, true, false);
            pm.normal = world.upload_texture(ms.normal, false, true);
            pm.metallic_roughness = world.upload_texture(ms.metallic_roughness, false, false);
            pm.metallic = 1.0f;
            pm.roughness = 1.0f;
            pm.normal_scale = 1.0f;
            mat_rose_medallion_ = world.add_material(pm);
        }
        {
            const auto lbl = guerrilla::rose::generate_front_label_texture(1024u);
            renderer::PbrMaterial pm{};
            pm.base_color = world.upload_texture(lbl, true, false);
            pm.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f};
            pm.emissive_factor = {0.06f, 0.058f, 0.068f}; // subtle frosted-platinum gleam on crystal
            pm.metallic = 0.35f;
            pm.roughness = 0.18f;
            pm.clearcoat_factor = 0.90f;
            pm.clearcoat_roughness = 0.06f;
            pm.alpha_cutoff = 0.25f;
            pm.double_sided = false;
            mat_rose_label_ = world.add_material(pm);
        }
        {
            // Reserved liquid fallback material (liquid uses native MAT_LIQUID = 14 nested dielectric!)
            renderer::PbrMaterial pm{};
            pm.base_color_factor = {0.58f, 0.085f, 0.28f, 1.0f};
            pm.metallic = 0.0f;
            pm.roughness = 0.04f;
            mat_rose_liquid_ = world.add_material(pm);
        }
        for (int mi = 0; mi < 4; ++mi) {
            const auto mode = static_cast<guerrilla::rose::LightPreset>(mi);
            const auto tex = guerrilla::rose::generate_velvet_backdrop_texture(mode, 512u, 512u);
            renderer::PbrMaterial pm{};
            pm.base_color = world.upload_texture(tex, true, false);
            // Deep luxury aubergine-plum velvet matching HTML bgScene 1:1 (matte, zero washed-out magenta glare!)
            pm.emissive_factor = (mode == guerrilla::rose::LightPreset::MotionGraphic) ? Vec3{0.18f, 0.12f, 0.14f}
                               : (mode == guerrilla::rose::LightPreset::SoftStudio)    ? Vec3{0.011f, 0.0042f, 0.0105f}
                               : (mode == guerrilla::rose::LightPreset::AdStudio)      ? Vec3{0.0065f, 0.0024f, 0.0062f}
                               : Vec3{0.0f, 0.0f, 0.0f};
            pm.metallic = 0.0f;
            pm.roughness = (mode == guerrilla::rose::LightPreset::Sunlight) ? 0.82f
                         : (mode == guerrilla::rose::LightPreset::MotionGraphic) ? 0.90f
                         : 0.95f; // pure matte dark luxury velvet
            pm.specular_factor = (mode == guerrilla::rose::LightPreset::Sunlight) ? 0.25f : 0.05f;
            mat_rose_backdrop_[mi] = world.add_material(pm);
        }

        // Pre-generate 2048x1024 1:1 Studio Softbox HDRI domes (AdStudio, SoftStudio, MotionGraphic)
        rose_hdri_[static_cast<int>(guerrilla::rose::LightPreset::AdStudio)] =
            guerrilla::rose::generate_rose_studio_hdri(guerrilla::rose::LightPreset::AdStudio, 2048u, 1024u);
        rose_hdri_[static_cast<int>(guerrilla::rose::LightPreset::SoftStudio)] =
            guerrilla::rose::generate_rose_studio_hdri(guerrilla::rose::LightPreset::SoftStudio, 2048u, 1024u);
        rose_hdri_[static_cast<int>(guerrilla::rose::LightPreset::MotionGraphic)] =
            guerrilla::rose::generate_rose_studio_hdri(guerrilla::rose::LightPreset::MotionGraphic, 1024u, 512u);

        // Synthesized 48 kHz studio audio clips
        rose_sfx_cap_open_  = guerrilla::rose::make_cap_sound_clip(true);
        rose_sfx_cap_close_ = guerrilla::rose::make_cap_sound_clip(false);
        rose_sfx_spritz_    = guerrilla::rose::make_spritz_sound_clip();
    }

    void rose_compute_camera_pose(f32 theta, f32 phi, f32 zoom, const Vec3& tgt_local,
                                  Vec3& out_pos, f32& out_yaw, f32& out_pitch) const noexcept {
        constexpr f32 kFit = 3.85f;
        const f32 r = kFit * std::clamp(zoom, 0.45f, 1.70f);
        const f32 sp = std::sin(phi);
        const f32 cp = std::cos(phi);
        const Vec3 tgt = rose_origin_ + tgt_local * rose_scale_;
        out_pos = {
            tgt.x + r * sp * std::sin(theta),
            std::max(0.22f, tgt.y + r * cp),
            tgt.z + r * sp * std::cos(theta)
        };
        const Vec3 to_t = math::normalize(tgt - out_pos);
        out_yaw = std::atan2(to_t.z, to_t.x);
        out_pitch = std::asin(std::clamp(to_t.y, -0.96f, 0.96f));
    }

    void rose_select_camera_preset(int idx, bool instant = false) noexcept {
        const int ci = std::clamp(idx, 0, 3);
        rose_cam_preset_ = ci;
        const auto& p = guerrilla::rose::kCameraPresets[static_cast<usize>(ci)];
        rose_cam_theta_ = p.theta;
        rose_cam_phi_ = p.phi;
        rose_cam_zoom_ = p.zoom;
        rose_cam_tgt_ = p.target;

        Vec3 pos{};
        f32 yaw = 0.0f, pitch = 0.0f;
        rose_compute_camera_pose(rose_cam_theta_, rose_cam_phi_, rose_cam_zoom_, rose_cam_tgt_, pos, yaw, pitch);
        if (instant) {
            requested_cam_pos = pos;
            requested_cam_yaw = yaw;
            requested_cam_pitch = pitch;
            camera_reset_requested = true;
        } else {
            glide_target_pos = pos;
            glide_target_yaw = yaw;
            glide_target_pitch = pitch;
            camera_glide_start_req = true;
        }
    }

    void apply_rose_lighting_mode(renderer::WorldRenderer& world) {
        if (!rose_active_) return;
        const int mi = std::clamp(rose_light_mode_, 0, 3);
        const auto mode = static_cast<guerrilla::rose::LightPreset>(mi);

        // Update cyclorama material & TLAS participation:
        // In Studio modes, cyclorama is visible to primary camera rays (velvet backdrop + floor shadow) while
        // RT reflection & crystal refraction rays see our 2048x1024 1:1 HDR Studio Softbox Dome (bgScene vs env separation!).
        const bool use_studio_hdri = (mode != guerrilla::rose::LightPreset::Sunlight);
        if (rose_cyc_idx_ >= 0 && rose_cyc_idx_ < static_cast<int>(entities.size())) {
            auto& cyc = entities[static_cast<usize>(rose_cyc_idx_)];
            cyc.material = mat_rose_backdrop_[mi];
            cyc.visible = true;
            cyc.casts_shadow = !use_studio_hdri;
        }

        if (use_studio_hdri) {
            if (rose_hdri_uploaded_mode_ != mi && !rose_hdri_[mi].rgba16f.empty()) {
                (void)world.set_hdri_image(rose_hdri_[mi]);
                rose_hdri_uploaded_mode_ = mi;
            }
            hdri_studio_.active = false;
            sky.hdri_calibration = 1.0f;
            sky.hdri_intensity = rose_bg_bright_;
            sky.hdri_rotation_deg = rose_studio_az_deg_;
            sky.hdri_backdrop_blur = 0.0f;
            sky.hdri_bg_brightness = rose_bg_bright_;
        } else {
            if (rose_hdri_uploaded_mode_ != -1 || world.has_hdri_environment()) {
                world.clear_hdri_environment();
                rose_hdri_uploaded_mode_ = -1;
            }
            sky.hdri_intensity = 0.0f;
        }

        const f32 az_rad = math::radians(rose_studio_az_deg_);
        const f32 ca = std::cos(az_rad), sa = std::sin(az_rad);
        auto rot_y = [&](Vec3 v) noexcept -> Vec3 {
            return {ca * v.x + sa * v.z, v.y, -sa * v.x + ca * v.z};
        };

        const Vec3 aim_ctr = rose_origin_ + Vec3{0.0f, 0.45f * rose_scale_, 0.0f};
        auto place_rect = [&](int idx, Vec3 rel_pos, Vec3 col, f32 intensity, f32 rw, f32 rh, bool enabled) {
            if (idx < 0 || idx >= static_cast<int>(entities.size())) return;
            auto& l = entities[static_cast<usize>(idx)];
            const Vec3 wp = aim_ctr + rot_y(rel_pos);
            l.position = wp;
            const Vec3 dir = math::normalize(aim_ctr - wp);
            // Point rect light's local forward (-Z) toward aim_ctr
            const f32 yaw_d = math::degrees(std::atan2(-dir.x, -dir.z));
            const f32 pitch_d = math::degrees(std::asin(std::clamp(dir.y, -0.98f, 0.98f)));
            l.rotation_deg = {pitch_d, yaw_d, 0.0f};
            l.light->color = col;
            l.light->intensity = enabled ? intensity * rose_bg_bright_ : 0.0f;
            l.light->radius = rw;
            l.light->height = rh;
            l.light->range = 24.0f;
            l.light->shadows = true;
            l.visible = enabled;
        };

        if (mode == guerrilla::rose::LightPreset::Sunlight) {
            // Physical Sunlight Outdoor Pedestal mode (exact HTML Sun Azimuth / Elevation / Exposure / Saturation)
            sky.preset_id = 0;
            sky.sun_hour = 12.0f; // solar noon so sun_tilt equals exact solar elevation angle!
            sky.sun_azimuth = rose_sun_az_deg_;
            sky.sun_tilt = rose_sun_el_deg_;
            sky.dynamic_360_sky = false;
            sky.sun_intensity = 5.2f;
            sky.sun_color = {1.00f, 0.94f, 0.85f};
            sky.sky_zenith = {0.14f, 0.36f, 0.92f};
            sky.sky_horizon = {0.58f, 0.78f, 1.05f};
            sky.ground_color = {0.72f, 0.66f, 0.60f};
            sky.ambient = 0.36f;
            sky.sky_gain = 1.05f;
            sky.fog_density = 0.004f;
            sky.exposure = rose_sun_exp_;
            sky.saturation = rose_sun_sat_;
            sky.bloom = 0.10f;
            sky.auto_exposure = 0.0f;
            sky.tonemap_mode = 1; // ACES Filmic (matches HTML tmo())

            for (int li = 0; li < 6; ++li) place_rect(rose_light_idx_[li], {0, 4, 0}, {1, 1, 1}, 0.0f, 1.0f, 1.0f, false);
        } else if (mode == guerrilla::rose::LightPreset::MotionGraphic) {
            // Editorial high-key Motion Graphic mode
            sky.preset_id = 3;
            sky.sun_intensity = 0.0f;
            sky.sky_zenith = {0.06f, 0.06f, 0.08f};
            sky.sky_horizon = {0.08f, 0.07f, 0.09f};
            sky.ground_color = {0.05f, 0.04f, 0.06f};
            sky.ambient = 0.24f;
            sky.sky_gain = 0.85f;
            sky.fog_density = 0.0f;
            sky.exposure = 1.18f;
            sky.saturation = 1.18f;
            sky.bloom = 0.08f;
            sky.auto_exposure = 0.0f;
            sky.tonemap_mode = 1;

            place_rect(rose_light_idx_[0], { 0.0f,  0.3f, -3.2f}, {1.00f, 0.72f, 0.86f}, 85.0f, 2.4f, 2.0f, true);
            place_rect(rose_light_idx_[1], { 4.2f,  0.4f,  1.2f}, {1.00f, 0.98f, 1.00f}, 75.0f, 1.2f, 3.2f, true);
            place_rect(rose_light_idx_[2], {-0.5f,  4.4f,  0.6f}, {1.00f, 1.00f, 1.00f}, 95.0f, 2.2f, 0.7f, true);
            place_rect(rose_light_idx_[3], {-4.0f,  0.5f,  0.6f}, {0.98f, 0.94f, 0.98f}, 55.0f, 0.8f, 3.0f, true);
            place_rect(rose_light_idx_[4], { 3.5f,  0.5f, -2.0f}, {0.95f, 0.98f, 1.00f}, 45.0f, 0.3f, 3.4f, true);
            place_rect(rose_light_idx_[5], { 0.0f,  2.8f, -2.8f}, {1.00f, 1.00f, 1.00f}, 40.0f, 3.0f, 0.25f, true);
        } else {
            // Ad Studio (0) & Soft Studio (1) — dark plum velvet + sculpted Rect softboxes + glowing Rose backlight!
            const bool soft = (mode == guerrilla::rose::LightPreset::SoftStudio);
            sky.preset_id = 3;
            sky.sun_intensity = 0.0f;
            sky.sky_zenith  = soft ? Vec3{0.018f, 0.008f, 0.020f} : Vec3{0.005f, 0.002f, 0.006f};
            sky.sky_horizon = soft ? Vec3{0.036f, 0.014f, 0.034f} : Vec3{0.014f, 0.005f, 0.013f};
            sky.ground_color = {0.008f, 0.003f, 0.008f};
            sky.ambient = soft ? 0.16f : 0.08f;
            sky.sky_gain = 0.90f;
            sky.fog_density = 0.0f;
            sky.exposure = soft ? 1.24f : 1.32f;
            sky.saturation = 1.12f;
            sky.bloom = 0.18f;
            sky.auto_exposure = 0.0f;
            sky.tonemap_mode = 1; // ACES Filmic

            // Zero milky diffuse Rect lights inside the liquid volume: ALL razor-sharp 12.5 HDR softboxes
            // & 4.5 HDR rose backlight come from our 2048x1024 Studio HDRI; only 1 gentle overhead shadow light grounds the floor!
            place_rect(rose_light_idx_[0], { 0.15f, 0.3f, -2.5f}, {1.00f, 0.24f, 0.54f}, 0.0f, 2.8f, 2.3f, false);
            place_rect(rose_light_idx_[1], { 2.8f,  3.6f,  1.8f}, {1.00f, 0.96f, 0.99f}, soft ? 12.0f : 8.5f, 1.25f, 1.8f, true);
            place_rect(rose_light_idx_[2], {-0.8f,  3.8f,  1.2f}, {0.96f, 0.97f, 1.00f}, 0.0f, 2.2f, 0.65f, false);
            place_rect(rose_light_idx_[3], {-3.5f,  0.8f,  1.6f}, {0.96f, 0.95f, 1.00f}, 0.0f, 0.35f, 3.4f, false);
            place_rect(rose_light_idx_[4], { 3.2f,  0.6f, -1.8f}, {0.94f, 0.96f, 1.00f}, 0.0f, 0.25f, 3.6f, false);
            place_rect(rose_light_idx_[5], { 0.0f,  2.5f, -2.5f}, {1.00f, 0.92f, 1.00f}, 0.0f, 3.2f, 0.24f, false);
        }

        world.invalidate_shadows();
        world.invalidate_contact_ao();
    }

    void load_rose_de_mai_showcase(renderer::WorldRenderer& world) {
        exit_mesh_edit_mode();
        exit_cine_camera_pilot();
        clear_terrain_runtimes();
        ensure_rose_showcase_resources(world);
        rose_hdri_uploaded_mode_ = -1;

        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = true;
        clay_scene = false;
        bm_scene_active_ = false;
        inspect_sky = false;
        inspect_camera = false;
        entities.clear();
        clear_undo_history();
        selected = -1;

        rose_active_ = true;
        rose_prop_live_ = false;
        rose_ui_hidden_ = false;
        rose_cinematic_tour_ = true;
        rose_tour_timer_ = 0.0f;
        rose_light_mode_ = static_cast<int>(guerrilla::rose::LightPreset::AdStudio);
        rose_studio_az_deg_ = 0.0f;
        rose_bg_bright_ = 1.0f;
        rose_sun_az_deg_ = 215.0f;
        rose_sun_el_deg_ = 34.0f;
        rose_sun_exp_ = 0.95f;
        rose_sun_sat_ = 1.15f;
        rose_fill_ml_ = 84.0f;
        rose_phys_.reset();
        rose_phys_.set_fill_ml(rose_fill_ml_);
        rose_mist_.drops.clear();

        // Showcase opens in clean Luxury Fullscreen Viewport (1-click "Studio Editor" switches to full editor panels!)
        viewport_maximized = true;
        editor_mode = true;

        // Enable NOVA Lumina RT + Ground-Truth Path Tracing for photorealistic crystal glass & rose liquid!
        render_controls.ray_tracing = true;
        render_controls.path_tracing = true;
        render_controls.pt_denoise = true;
        render_controls.pt_restore = true;
        render_controls.pt_max_bounces = 6u;

        // Exact optical crystal glass & jewel-grade ruby-rose perfume Beer-Lambert properties (matches HTML sig={0.95, 3.4, 1.9}!)
        ui_glass_ior_ = 1.52f;
        ui_glass_abs_ = 0.02f;
        ui_glass_rough_ = 0.004f;
        ui_glass_disp_ = 0.032f;
        ui_liquid_ior_ = 1.333f;
        ui_liquid_abs_ = 1.65f;
        ui_bubbles_ = 0.35f;
        ui_tint_ = {0.58f, 0.085f, 0.28f}; // Deep jewel ruby-rose Beer-Lambert absorption with luminous hot-pink backlight!

        rose_scale_ = 0.78f;
        rose_origin_ = {0.0f, 1.13f * rose_scale_, 0.0f}; // sits flush on y = 0.0 studio pedestal!
        const Vec3 sc_v{rose_scale_, rose_scale_, rose_scale_};

        // 1. Studio Velvet Cyclorama Backdrop & Floor (casts_shadow=true so it enters scene_tlas for RT refraction & reflections!)
        {
            CraftEntity cyc;
            cyc.name = "Rose_Studio_Cyclorama";
            cyc.kind = EntityKind::Plane;
            cyc.mesh = m_rose_cyc_;
            cyc.material = mat_rose_backdrop_[0];
            cyc.position = {0.0f, 0.0f, 0.0f};
            cyc.scale = {1.0f, 1.0f, 1.0f};
            cyc.local_center = {0.0f, 3.0f, -2.0f};
            cyc.half_extents = {44.0f, 18.0f, 24.0f};
            cyc.casts_shadow = true;
            cyc.has_collider = false;
            cyc.world_lock_uv = false;
            entities.push_back(std::move(cyc));
            rose_cyc_idx_ = static_cast<int>(entities.size()) - 1;
        }

        // Dynamic GPU meshes for live sloshing liquid & rising micro-bubbles
        {
            renderer::MeshData lmd;
            guerrilla::rose::RoseLiquidMeshBuilder::fill_vertices(rose_phys_, lmd.vertices, &lmd.indices);
            rose_liquid_verts_ = lmd.vertices;
            m_rose_liquid_dyn_ = world.upload_dynamic(lmd);

            renderer::MeshData bmd;
            guerrilla::rose::RoseBubblesMeshBuilder::fill_vertices(rose_phys_, bmd.vertices, &bmd.indices);
            rose_bubble_verts_ = bmd.vertices;
            m_rose_bubbles_dyn_ = world.upload_dynamic(bmd);
        }

        auto add_part = [&](const char* name, renderer::MeshId mesh, renderer::MaterialId mat, bool casts_sh, bool two_s = false) -> int {
            CraftEntity e;
            e.name = name;
            e.kind = EntityKind::Mesh;
            e.mesh = mesh;
            e.material = mat;
            e.position = rose_origin_;
            e.scale = sc_v;
            e.local_center = {0.0f, 0.45f, 0.0f};
            e.half_extents = {0.85f, 1.75f, 0.55f};
            e.casts_shadow = casts_sh;
            e.two_sided = two_s;
            e.world_lock_uv = false;
            e.has_collider = false;
            entities.push_back(std::move(e));
            return static_cast<int>(entities.size()) - 1;
        };

        // Order: dielectrics (casts_shadow=true -> ALL participate in scene_tlas for nested Snell refraction!)
        rose_body_idx_[0] = add_part("Rose_Perfume_Liquid",   m_rose_liquid_dyn_,  {}, true);
        rose_body_idx_[1] = add_part("Rose_Micro_Bubbles",    m_rose_bubbles_dyn_, {}, true);
        rose_body_idx_[2] = add_part("Rose_Dip_Tube",         m_rose_tube_,        {}, true);
        rose_body_idx_[3] = add_part("Rose_Glass_Flacon",     m_rose_glass_,       {}, true);
        rose_body_idx_[4] = add_part("Rose_Gunmetal_Collar",  m_rose_collar_,      mat_rose_gunmetal_, true);
        rose_body_idx_[5] = add_part("Rose_Atomizer_Nozzle",  m_rose_atomizer_,    mat_rose_atomizer_, true);
        rose_body_idx_[6] = add_part("Rose_Front_Label",      m_rose_label_,       mat_rose_label_,    false);

        rose_cap_idx_[0]  = add_part("Rose_Cap_Skirt",        m_rose_cap_skirt_,     mat_rose_gunmetal_,  true);
        rose_cap_idx_[1]  = add_part("Rose_Cap_Knurl_Band",   m_rose_cap_knurl_,     mat_rose_knurl_,     true);
        rose_cap_idx_[2]  = add_part("Rose_Cap_Chrome_Bevel", m_rose_cap_bevel_,     mat_rose_chrome_,    true);
        rose_cap_idx_[3]  = add_part("Rose_Cap_Logo_Emblem",  m_rose_cap_medallion_, mat_rose_medallion_, true);

        // 6 Physical MegaLights Rect Studio Softboxes (Back Rose Glow at index 0 for rt_liquid_backlit_glow!)
        const char* light_names[6] = {
            "Softbox_Back_Rose_Glow", "Softbox_Right_Key", "Softbox_Top_Strip",
            "Softbox_Left_Edge_Blade", "Softbox_Right_Rim_Blade", "Softbox_Back_Rim_Strip"
        };
        for (int li = 0; li < 6; ++li) {
            CraftEntity l;
            l.name = light_names[li];
            l.kind = EntityKind::PointLight;
            l.mesh = {}; // Invisible studio softbox emitter (no floating lightbulb sphere in shot!)
            l.material = {};
            l.light->type = renderer::LightType::Rect;
            l.scale = {1.0f, 1.0f, 1.0f};
            l.half_extents = {0.35f, 0.35f, 0.35f};
            l.casts_shadow = false;
            entities.push_back(std::move(l));
            rose_light_idx_[li] = static_cast<int>(entities.size()) - 1;
        }

        bottle_entity_ = -1; // disable cylindrical glass bottle analytic override
        apply_rose_lighting_mode(world);
        rose_select_camera_preset(0, true);
        toast("ROSE De mai — Luxury Lumina RT Showcase Ready");
    }

    void pause_rose_tour() noexcept { rose_cinematic_tour_ = false; }

    void rose_trigger_spray() {
        if (!rose_phys_.cap_open) {
            (void)rose_phys_.toggle_cap();
            rose_phys_.pending_spray = true;
            if (rose_sfx_cap_open_) {
                audio::AudioSource src{}; src.spatial_blend = 0.0f; src.gain = 0.72f;
                (void)audio_world_.play(rose_sfx_cap_open_, src);
            }
            toast("Opening cap to spray ROSE De mai...");
        } else {
            rose_emit_mist_now();
        }
    }

    void rose_emit_mist_now() {
        const Vec3 bp = rose_origin_ + rose_phys_.c * rose_scale_;
        const Vec3 nozzle = bp + rose_phys_.rotate_vec({0.0f, 1.66f * rose_scale_, 0.22f * rose_scale_});
        const Vec3 fwd = math::normalize(rose_phys_.rotate_vec({0.0f, 0.16f, 1.0f}));
        const Vec3 rgt = math::normalize(rose_phys_.rotate_vec({1.0f, 0.0f, 0.0f}));
        const Vec3 upv = math::normalize(rose_phys_.rotate_vec({0.0f, 1.0f, 0.0f}));
        rose_mist_.emit_spritz(nozzle, fwd, rgt, upv);
        if (rose_sfx_spritz_) {
            audio::AudioSource src{}; src.spatial_blend = 0.0f; src.gain = 0.75f;
            (void)audio_world_.play(rose_sfx_spritz_, src);
        }
        toast("ROSE De mai Spritz!");
    }

    // Spawn a reusable, freely movable/rotatable/scalable ROSE De mai Bottle + Live Sloshing Liquid
    // inside ANY scene (Empty Level, Pitch Black, City, Village, etc.) from Shift+A or Content Browser!
    int spawn_rose_de_mai_bottle(renderer::WorldRenderer& world, Vec3 pos, f32 yaw_deg = 0.0f) {
        ensure_rose_showcase_resources(world);
        push_undo("Spawn ROSE De mai Bottle");

        rose_fill_ml_ = 84.0f;
        rose_phys_.reset();
        rose_phys_.set_fill_ml(rose_fill_ml_);
        rose_phys_.spawn_ripple(0.55f);
        rose_phys_.bub_e = 0.35f;
        rose_phys_.wake = true;
        rose_phys_.active = true;

        // Ensure dynamic GPU meshes for live sloshing ruby liquid & rising micro-bubbles exist and are fresh
        if (m_rose_liquid_dyn_.id == 0u) {
            renderer::MeshData lmd;
            guerrilla::rose::RoseLiquidMeshBuilder::fill_vertices(rose_phys_, lmd.vertices, &lmd.indices);
            rose_liquid_verts_ = lmd.vertices;
            m_rose_liquid_dyn_ = world.upload_dynamic(lmd);
        } else {
            guerrilla::rose::RoseLiquidMeshBuilder::fill_vertices(rose_phys_, rose_liquid_verts_, nullptr);
            if (!rose_liquid_verts_.empty()) world.update_vertices(m_rose_liquid_dyn_, rose_liquid_verts_);
        }
        if (m_rose_bubbles_dyn_.id == 0u) {
            renderer::MeshData bmd;
            guerrilla::rose::RoseBubblesMeshBuilder::fill_vertices(rose_phys_, bmd.vertices, &bmd.indices);
            rose_bubble_verts_ = bmd.vertices;
            m_rose_bubbles_dyn_ = world.upload_dynamic(bmd);
        } else {
            guerrilla::rose::RoseBubblesMeshBuilder::fill_vertices(rose_phys_, rose_bubble_verts_, nullptr);
            if (!rose_bubble_verts_.empty()) world.update_vertices(m_rose_bubbles_dyn_, rose_bubble_verts_);
        }

        // Apply authentic optical crystal glass (16-bounce + prism dispersion) & Beer-Lambert ruby perfume settings
        ui_glass_ior_ = 1.52f;
        ui_glass_abs_ = 0.045f;
        ui_glass_rough_ = 0.004f;
        ui_glass_disp_ = 0.052f;
        ui_liquid_ior_ = 1.36f;
        ui_liquid_abs_ = 1.35f;
        ui_bubbles_ = 0.35f;
        ui_tint_ = {0.96f, 0.24f, 0.56f};

        const f32 prop_sc = 0.45f;
        const Vec3 base_pos{pos.x, pos.y + 1.13f * prop_sc, pos.z};
        const Vec3 sc_v{prop_sc, prop_sc, prop_sc};
        const Vec3 rot_v{0.0f, yaw_deg, 0.0f};
        const u32 gid = next_group_id_++;

        auto add_prop_part = [&](const char* name, renderer::MeshId mesh, renderer::MaterialId mat,
                                 bool casts_sh, bool collider) -> int {
            CraftEntity e;
            e.name = name;
            e.kind = EntityKind::Mesh;
            e.mesh = mesh;
            e.material = mat;
            e.position = base_pos;
            e.rotation_deg = rot_v;
            e.scale = sc_v;
            e.group_id = gid;
            e.local_center = {0.0f, 0.45f, 0.0f};
            e.half_extents = {0.85f, 1.75f, 0.55f};
            e.casts_shadow = casts_sh;
            e.two_sided = false;
            e.world_lock_uv = false;
            e.has_collider = collider;
            entities.push_back(std::move(e));
            return static_cast<int>(entities.size()) - 1;
        };

        // Dielectrics (casts_shadow=true -> enter scene_tlas for nested Snell refraction in Hardware RT!)
        rose_body_idx_[0] = add_prop_part("Rose_Perfume_Liquid",   m_rose_liquid_dyn_,  {}, true, false);
        rose_body_idx_[1] = add_prop_part("Rose_Micro_Bubbles",    m_rose_bubbles_dyn_, {}, true, false);
        rose_body_idx_[2] = add_prop_part("Rose_Dip_Tube",         m_rose_tube_,        {}, true, false);
        rose_body_idx_[3] = add_prop_part("Rose_Glass_Flacon",     m_rose_glass_,       {}, true, true);
        rose_body_idx_[4] = add_prop_part("Rose_Gunmetal_Collar",  m_rose_collar_,      mat_rose_gunmetal_, true, false);
        rose_body_idx_[5] = add_prop_part("Rose_Atomizer_Nozzle",  m_rose_atomizer_,    mat_rose_atomizer_, true, false);
        rose_body_idx_[6] = add_prop_part("Rose_Front_Label",      m_rose_label_,       mat_rose_label_,    false, false);

        rose_cap_idx_[0]  = add_prop_part("Rose_Cap_Skirt",        m_rose_cap_skirt_,     mat_rose_gunmetal_,  true, false);
        rose_cap_idx_[1]  = add_prop_part("Rose_Cap_Knurl_Band",   m_rose_cap_knurl_,     mat_rose_knurl_,     true, false);
        rose_cap_idx_[2]  = add_prop_part("Rose_Cap_Chrome_Bevel", m_rose_cap_bevel_,     mat_rose_chrome_,    true, false);
        rose_cap_idx_[3]  = add_prop_part("Rose_Cap_Logo_Emblem",  m_rose_cap_medallion_, mat_rose_medallion_, true, false);

        rose_prop_live_ = true;
        rose_prop_group_id_ = gid;
        rose_prop_prev_pos_ = base_pos;
        rose_prop_prev_vel_ = {0.0f, 0.0f, 0.0f};
        rose_prop_prev_q_ = studio_euler_to_quat(rot_v);

        const int hero_idx = rose_body_idx_[3];
        select_single(hero_idx);
        physics_world_dirty_ = true;
        scene_dirty = true;
        world.invalidate_shadows();
        world.invalidate_contact_ao();
        toast("Spawned ROSE De mai Bottle + Live Liquid (Move / Rotate to slosh!)");
        return hero_idx;
    }

    void step_rose_de_mai_showcase(renderer::WorldRenderer& world, f32 dt,
                                   const platform::Input& input, bool user_moving_cam) {
        if (!rose_active_) {
            if (!rose_prop_live_) return;
            if (rose_body_idx_[3] < 0 || rose_body_idx_[3] >= static_cast<int>(entities.size()) ||
                entities[static_cast<usize>(rose_body_idx_[3])].mesh.id != m_rose_glass_.id) {
                rose_prop_live_ = false;
                return;
            }
            const auto& fl = entities[static_cast<usize>(rose_body_idx_[3])];
            const f32 safe_dt = std::clamp(dt, 1.0f / 240.0f, 0.05f);
            const f32 inv_sc = 1.0f / std::max({std::abs(fl.scale.x), std::abs(fl.scale.y), std::abs(fl.scale.z), 0.12f});
            const Vec3 cur_vel = (fl.position - rose_prop_prev_pos_) * (1.0f / safe_dt);
            Vec3 ext_accel = (cur_vel - rose_prop_prev_vel_) * (0.45f * inv_sc / safe_dt);
            const f32 alen = math::length(ext_accel);
            if (alen > 42.0f) ext_accel = ext_accel * (42.0f / alen);

            const math::Quat cur_q = fl.orientation();
            const f32 qdot = std::abs(cur_q.x * rose_prop_prev_q_.x + cur_q.y * rose_prop_prev_q_.y +
                                      cur_q.z * rose_prop_prev_q_.z + cur_q.w * rose_prop_prev_q_.w);
            if (qdot < 0.99992f) {
                // Inject subtle slosh impulse when user rotates or tilts the bottle with Gizmos!
                const f32 ang_kick = std::min(22.0f, std::acos(std::clamp(qdot, 0.0f, 1.0f)) * 2.0f / safe_dt * 4.5f);
                ext_accel.x += ang_kick * 0.45f;
                ext_accel.z += ang_kick * 0.25f;
            }
            rose_prop_prev_pos_ = fl.position;
            rose_prop_prev_vel_ = cur_vel * 0.85f;
            rose_prop_prev_q_ = cur_q;

            const bool was_active = rose_phys_.active || rose_phys_.wake;
            (void)rose_phys_.update_attached(dt, ext_accel, cur_q);
            rose_mist_.update(dt);
            if (was_active || rose_phys_.active) {
                guerrilla::rose::RoseLiquidMeshBuilder::fill_vertices(rose_phys_, rose_liquid_verts_, nullptr);
                if (m_rose_liquid_dyn_.id != 0u && !rose_liquid_verts_.empty()) {
                    world.update_vertices(m_rose_liquid_dyn_, rose_liquid_verts_);
                }
                guerrilla::rose::RoseBubblesMeshBuilder::fill_vertices(rose_phys_, rose_bubble_verts_, nullptr);
                if (m_rose_bubbles_dyn_.id != 0u && !rose_bubble_verts_.empty()) {
                    world.update_vertices(m_rose_bubbles_dyn_, rose_bubble_verts_);
                }
            }
            return;
        }
        if (rose_body_idx_[3] < 0 || rose_body_idx_[3] >= static_cast<int>(entities.size())) {
            rose_active_ = false;
            return;
        }
        (void)input;

        // If the user manually grabs/orbits the camera, pause auto cinematic tour seamlessly
        if (user_moving_cam && rose_cinematic_tour_) {
            rose_cinematic_tour_ = false;
        }

        // Advance 120 Hz sloshing bottle & cap animation physics
        const bool was_active = rose_phys_.active || rose_phys_.wake;
        const bool fire_spray = rose_phys_.update(dt);
        if (fire_spray) {
            rose_emit_mist_now();
        }

        // Advance 3D volumetric mist particles
        rose_mist_.update(dt);

        // Update dynamic liquid & micro-bubbles GPU vertex buffers only when physics is active (keeps PT converging at idle!)
        if (was_active || rose_phys_.active) {
            guerrilla::rose::RoseLiquidMeshBuilder::fill_vertices(rose_phys_, rose_liquid_verts_, nullptr);
            if (m_rose_liquid_dyn_.id != 0u && !rose_liquid_verts_.empty()) {
                world.update_vertices(m_rose_liquid_dyn_, rose_liquid_verts_);
            }
            guerrilla::rose::RoseBubblesMeshBuilder::fill_vertices(rose_phys_, rose_bubble_verts_, nullptr);
            if (m_rose_bubbles_dyn_.id != 0u && !rose_bubble_verts_.empty()) {
                world.update_vertices(m_rose_bubbles_dyn_, rose_bubble_verts_);
            }

            // Convert quaternion to Euler XYZ degrees for all bottle & cap entities
            const Mat4 rm = rose_phys_.rotation_mat();
            const f32 sy = std::clamp(-rm.m[0][2], -1.0f, 1.0f);
            const f32 ry_rad = std::asin(sy);
            const f32 rx_rad = std::atan2(rm.m[1][2], rm.m[2][2]);
            const f32 rz_rad = std::atan2(rm.m[0][1], rm.m[0][0]);
            const Vec3 rot_deg{math::degrees(rx_rad), math::degrees(ry_rad), math::degrees(rz_rad)};
            const Vec3 base_pos = rose_origin_ + rose_phys_.c * rose_scale_;
            const Vec3 cap_pos = base_pos + rose_phys_.rotate_vec({0.0f, rose_phys_.cap_lift * rose_scale_, 0.0f});

            for (int idx : rose_body_idx_) {
                if (idx >= 0 && idx < static_cast<int>(entities.size())) {
                    entities[static_cast<usize>(idx)].position = base_pos;
                    entities[static_cast<usize>(idx)].rotation_deg = rot_deg;
                }
            }
            for (int idx : rose_cap_idx_) {
                if (idx >= 0 && idx < static_cast<int>(entities.size())) {
                    entities[static_cast<usize>(idx)].position = cap_pos;
                    entities[static_cast<usize>(idx)].rotation_deg = rot_deg;
                }
            }
        }

        // Optional Cinematic Turntable Tour (smooth slow orbit + periodic cap/spray/shake showcase!)
        if (rose_cinematic_tour_ && !camera_glide_active && editor_mode) {
            rose_cam_theta_ += dt * 0.18f;
            Vec3 pos{};
            f32 yaw = 0.0f, pitch = 0.0f;
            rose_compute_camera_pose(rose_cam_theta_, rose_cam_phi_, rose_cam_zoom_, rose_cam_tgt_, pos, yaw, pitch);
            requested_cam_pos = pos;
            requested_cam_yaw = yaw;
            requested_cam_pitch = pitch;
            camera_reset_requested = true;

            rose_tour_timer_ += dt;
            if (rose_tour_timer_ > 6.5f) {
                rose_tour_timer_ = 0.0f;
                const f32 r = rose_phys_.next_rand();
                if (r > 0.62f) {
                    rose_trigger_spray();
                } else if (r > 0.25f) {
                    rose_phys_.trigger_shake();
                } else if (rose_phys_.cap_open) {
                    (void)rose_phys_.toggle_cap();
                    if (rose_sfx_cap_close_) {
                        audio::AudioSource src{}; src.spatial_blend = 0.0f; src.gain = 0.72f;
                        (void)audio_world_.play(rose_sfx_cap_close_, src);
                    }
                }
            }
        }
    }

    // ---- Luxury Translucent Glassmorphism Control Deck (matching rose_de_mai_showcase.html) ----
    void draw_rose_showcase_hud(renderer::UiOverlay& ui, renderer::WorldRenderer& world,
                                const platform::Input& input, f32 W, f32 H, f32 sc,
                                f32 mx, f32 my, bool lmb_press, bool lmb_down) {
        if (!rose_active_ || project_hub || !editor_mode) return;
        (void)input;

        const Vec4 glass_bg{0.075f, 0.042f, 0.088f, 0.78f};
        const Vec4 glass_bd{0.96f, 0.76f, 0.88f, 0.22f};
        const Vec4 rose_hi {0.88f, 0.42f, 0.64f, 0.92f};
        const Vec4 rose_act{0.72f, 0.24f, 0.48f, 0.88f};
        const Vec4 rose_txt{0.99f, 0.94f, 0.97f, 1.00f};
        const Vec4 rose_sub{0.92f, 0.74f, 0.85f, 0.82f};
        const Vec4 btn_idle{0.18f, 0.11f, 0.20f, 0.62f};
        const Vec4 btn_hov {0.34f, 0.18f, 0.30f, 0.78f};

        const f32 top_off = viewport_maximized ? (164.0f * sc) : (main_viewport_rect.y + 74.0f * sc);
        const f32 left_off = viewport_maximized ? (16.0f * sc) : (main_viewport_rect.x + 14.0f * sc);
        const f32 right_edge = viewport_maximized ? (W - 16.0f * sc) : (main_viewport_rect.x + main_viewport_rect.z - 14.0f * sc);
        const f32 vp_cx = viewport_maximized ? (W * 0.5f) : (main_viewport_rect.x + main_viewport_rect.z * 0.5f);
        const f32 vp_bot = viewport_maximized ? (H - 46.0f * sc) : (main_viewport_rect.y + main_viewport_rect.w - 40.0f * sc);

        auto lux_btn = [&](f32 x, f32 y, f32 w, f32 h, std::string_view label, bool active, f32 fs = 12.0f) -> bool {
            const bool hov = (mx >= x && mx <= x + w && my >= y && my <= y + h);
            if (hov) pointer_over_ui_ = true;
            ui.rect_rounded(x, y, w, h, 9.0f * sc,
                            active ? rose_act : (hov ? btn_hov : btn_idle),
                            active ? rose_hi : (hov ? Vec4{0.96f, 0.74f, 0.86f, 0.55f} : glass_bd),
                            1.1f * sc);
            const f32 tw = ui.measure_text(label, fs * sc);
            ui.text(x + (w - tw) * 0.5f, y + (h - fs * sc) * 0.5f - 1.0f * sc, label, fs * sc, rose_txt);
            return hov && lmb_press;
        };

        auto lux_slider = [&](u32 id, f32 x, f32 y, f32 w, f32 h, std::string_view lbl,
                              f32& val, f32 vmin, f32 vmax, const char* fmt) -> bool {
            const bool hov = (mx >= x && mx <= x + w && my >= y && my <= y + h);
            if (hov || active_slider_id_ == id) pointer_over_ui_ = true;
            if (hov && lmb_press) active_slider_id_ = id;
            bool changed = false;
            if (active_slider_id_ == id) {
                if (lmb_down) {
                    const f32 t = std::clamp((mx - (x + 8.0f * sc)) / std::max(1.0f, w - 16.0f * sc), 0.0f, 1.0f);
                    const f32 nv = vmin + t * (vmax - vmin);
                    if (std::abs(nv - val) > 1e-4f) { val = nv; changed = true; }
                } else {
                    active_slider_id_ = 0u;
                }
            }
            const f32 t = std::clamp((val - vmin) / std::max(1e-5f, vmax - vmin), 0.0f, 1.0f);
            ui.rect_rounded(x, y, w, h, 8.0f * sc, {0.12f, 0.07f, 0.14f, 0.65f}, glass_bd, 1.0f * sc);
            ui.rect_rounded(x + 6.0f * sc, y + h - 7.0f * sc, w - 12.0f * sc, 3.5f * sc, 2.0f * sc, {1.0f, 1.0f, 1.0f, 0.16f});
            ui.rect_rounded(x + 6.0f * sc, y + h - 7.0f * sc, (w - 12.0f * sc) * t, 3.5f * sc, 2.0f * sc, rose_hi);
            ui.circle_filled(x + 6.0f * sc + (w - 12.0f * sc) * t, y + h - 5.2f * sc, 4.5f * sc, rose_txt, 12);
            ui.text(x + 8.0f * sc, y + 4.0f * sc, lbl, 10.8f * sc, rose_sub);
            char vbuf[32]{};
            std::snprintf(vbuf, sizeof(vbuf), fmt, val);
            const f32 vw = ui.measure_text(vbuf, 10.8f * sc);
            ui.text(x + w - vw - 8.0f * sc, y + 4.0f * sc, vbuf, 10.8f * sc, rose_txt);
            return changed;
        };

        // ---- TOP-LEFT BRAND BADGE ----
        if (!rose_ui_hidden_) {
            const f32 bw = 276.0f * sc;
            const f32 bh = 52.0f * sc;
            ui.rect_rounded(left_off, top_off, bw, bh, 14.0f * sc, glass_bg, glass_bd, 1.2f * sc);
            if (mx >= left_off && mx <= left_off + bw && my >= top_off && my <= top_off + bh) pointer_over_ui_ = true;
            // Crown-M emblem square
            ui.rect_rounded(left_off + 9.0f * sc, top_off + 9.0f * sc, 34.0f * sc, 34.0f * sc, 9.0f * sc,
                            {0.34f, 0.12f, 0.24f, 0.85f}, {0.96f, 0.74f, 0.86f, 0.35f}, 1.0f * sc);
            ui.text(left_off + 18.0f * sc, top_off + 17.0f * sc, "M", 16.0f * sc, rose_txt);
            ui.text(left_off + 52.0f * sc, top_off + 9.0f * sc, "R O S E   De mai", 14.5f * sc, rose_txt);
            ui.text(left_off + 52.0f * sc, top_off + 29.0f * sc, "NOVA Lumina RT · Luxury Path Tracing", 10.2f * sc, rose_sub);
        }

        // ---- TOP-RIGHT STATUS & MODE PILLS ----
        {
            const f32 ph = 34.0f * sc;
            f32 rx = right_edge;

            // Hide / Show HUD button
            const f32 hide_w = 78.0f * sc;
            rx -= hide_w;
            if (lux_btn(rx, top_off, hide_w, ph, rose_ui_hidden_ ? "Show UI" : "Hide UI", rose_ui_hidden_, 11.2f)) {
                rose_ui_hidden_ = !rose_ui_hidden_;
            }

            // Toggle Full NOVA Studio Editor vs Luxury Fullscreen
            const f32 ed_w = 104.0f * sc;
            rx -= ed_w + 8.0f * sc;
            if (lux_btn(rx, top_off, ed_w, ph, viewport_maximized ? "Studio Editor" : "Fullscreen", !viewport_maximized, 11.2f)) {
                viewport_maximized = !viewport_maximized;
            }

            // Path Tracer Toggle + Live SPP Badge
            const f32 pt_w = 148.0f * sc;
            rx -= pt_w + 8.0f * sc;
            const u32 spp = world.stats().pt_samples;
            const std::string pt_lbl = render_controls.path_tracing
                                           ? (spp >= 64u ? std::format("PT Ultra {}x", spp) : std::format("Path Trace {}x", std::max(1u, spp)))
                                           : "Hybrid Lumina RT";
            if (lux_btn(rx, top_off, pt_w, ph, pt_lbl, render_controls.path_tracing, 11.2f)) {
                render_controls.path_tracing = !render_controls.path_tracing;
                toast(render_controls.path_tracing ? "Ground-Truth Path Tracer: ON" : "Real-Time Hybrid Lumina RT: ON");
            }
        }

        if (rose_ui_hidden_) return;

        // ---- BOTTOM FLOATING LUXURY GLASS CONTROL DECK ----
        const f32 deck_w = std::min((viewport_maximized ? W : main_viewport_rect.z) - 28.0f * sc, 780.0f * sc);
        const f32 deck_h = 136.0f * sc;
        const f32 dx = vp_cx - deck_w * 0.5f;
        const f32 dy = vp_bot - deck_h;
        ui.rect_rounded(dx, dy, deck_w, deck_h, 18.0f * sc, glass_bg, glass_bd, 1.3f * sc);
        if (mx >= dx && mx <= dx + deck_w && my >= dy && my <= dy + deck_h) pointer_over_ui_ = true;

        const f32 pad = 12.0f * sc;
        const f32 in_w = deck_w - pad * 2.0f;
        f32 ry = dy + 10.0f * sc;

        // Row 1: 4 Primary Luxury Actions (Open/Close Cap, Spray Perfume, Shake Bottle, Cinematic Tour)
        {
            const f32 gap = 8.0f * sc;
            const f32 bw = (in_w - gap * 3.0f) * 0.25f;
            const f32 bh = 32.0f * sc;
            if (lux_btn(dx + pad, ry, bw, bh, rose_phys_.cap_open ? "Close Cap" : "Open Cap", rose_phys_.cap_open, 12.0f)) {
                const bool opened = rose_phys_.toggle_cap();
                auto clip = opened ? rose_sfx_cap_open_ : rose_sfx_cap_close_;
                if (clip) {
                    audio::AudioSource src{}; src.spatial_blend = 0.0f; src.gain = 0.72f;
                    (void)audio_world_.play(clip, src);
                }
                toast(opened ? "Cap Opened" : "Cap Closed");
            }
            if (lux_btn(dx + pad + (bw + gap), ry, bw, bh, "Spray Perfume", false, 12.0f)) {
                rose_trigger_spray();
            }
            if (lux_btn(dx + pad + (bw + gap) * 2.0f, ry, bw, bh, "Shake Bottle", rose_phys_.shake_t > 0.0f, 12.0f)) {
                rose_phys_.trigger_shake();
                toast("Shaking Bottle — Slosh & Micro-Bubbles");
            }
            if (lux_btn(dx + pad + (bw + gap) * 3.0f, ry, bw, bh, "Cinematic Tour", rose_cinematic_tour_, 12.0f)) {
                rose_cinematic_tour_ = !rose_cinematic_tour_;
                toast(rose_cinematic_tour_ ? "Cinematic Tour: ON" : "Cinematic Tour: PAUSED");
            }
            ry += bh + 8.0f * sc;
        }

        // Row 2: Perfume Level (15..92 ml) + Studio / Sunlight live sliders
        {
            const f32 gap = 8.0f * sc;
            const f32 sh = 32.0f * sc;
            if (rose_light_mode_ == static_cast<int>(guerrilla::rose::LightPreset::Sunlight)) {
                const f32 sw = (in_w - gap * 4.0f) / 5.0f;
                if (lux_slider(7401u, dx + pad, ry, sw, sh, "Perfume", rose_fill_ml_, 15.0f, 92.0f, "%.0f ml")) {
                    rose_phys_.set_fill_ml(rose_fill_ml_);
                }
                bool sun_chg = false;
                sun_chg |= lux_slider(7402u, dx + pad + (sw + gap),        ry, sw, sh, "Sun Azim", rose_sun_az_deg_, 0.0f, 360.0f, "%.0f°");
                sun_chg |= lux_slider(7403u, dx + pad + (sw + gap) * 2.0f, ry, sw, sh, "Sun Elev", rose_sun_el_deg_, 8.0f, 82.0f,  "%.0f°");
                sun_chg |= lux_slider(7404u, dx + pad + (sw + gap) * 3.0f, ry, sw, sh, "Exposure", rose_sun_exp_,    0.4f, 1.6f,   "%.2f");
                sun_chg |= lux_slider(7405u, dx + pad + (sw + gap) * 4.0f, ry, sw, sh, "Saturat.", rose_sun_sat_,    0.6f, 2.0f,   "%.2f");
                if (sun_chg) apply_rose_lighting_mode(world);
            } else {
                const f32 w0 = in_w * 0.42f;
                const f32 w1 = (in_w - w0 - gap * 2.0f) * 0.5f;
                if (lux_slider(7401u, dx + pad, ry, w0, sh, "Perfume Level", rose_fill_ml_, 15.0f, 92.0f, "%.0f ml")) {
                    rose_phys_.set_fill_ml(rose_fill_ml_);
                }
                bool lt_chg = false;
                lt_chg |= lux_slider(7406u, dx + pad + w0 + gap,           ry, w1, sh, "Light Angle", rose_studio_az_deg_, -90.0f, 90.0f, "%.0f°");
                lt_chg |= lux_slider(7407u, dx + pad + w0 + gap * 2.0f + w1, ry, w1, sh, "Studio Gain", rose_bg_bright_,     0.4f,  1.8f, "%.2fx");
                if (lt_chg) apply_rose_lighting_mode(world);
            }
            ry += sh + 8.0f * sc;
        }

        // Row 3: 4 Camera Presets (Left) + 4 Lighting Modes (Right)
        {
            const f32 bh = 28.0f * sc;
            const f32 gap = 5.0f * sc;
            const f32 half_w = (in_w - 14.0f * sc) * 0.5f;
            const f32 cw = (half_w - gap * 3.0f) * 0.25f;
            const char* cam_lbls[4] = {"Hero", "Front", "Cap Logo", "Knurl"};
            for (int ci = 0; ci < 4; ++ci) {
                if (lux_btn(dx + pad + static_cast<f32>(ci) * (cw + gap), ry, cw, bh, cam_lbls[ci], rose_cam_preset_ == ci, 11.0f)) {
                    rose_cinematic_tour_ = false;
                    rose_select_camera_preset(ci, false);
                }
            }
            const f32 lx0 = dx + pad + half_w + 14.0f * sc;
            const char* lt_lbls[4] = {"Ad Studio", "Soft", "Sunlight", "Motion GFX"};
            for (int li = 0; li < 4; ++li) {
                if (lux_btn(lx0 + static_cast<f32>(li) * (cw + gap), ry, cw, bh, lt_lbls[li], rose_light_mode_ == li, 10.6f)) {
                    rose_light_mode_ = li;
                    apply_rose_lighting_mode(world);
                    toast(std::string("Lighting Mode: ") + lt_lbls[li]);
                }
            }
        }
    }
