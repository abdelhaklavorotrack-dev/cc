    void toggle_megalights_showcase(const Vec3& anchor_pos) {
        if (megalights_showcase_) {
            megalights_showcase_ = false;
            mega_lights_.clear();
            mega_fixtures_.clear();
            sky = pre_megalights_sky_;
            toast("MegaLights Showcase: OFF (Restored Daylight Sky)");
            return;
        }
        pre_megalights_sky_ = sky;
        megalights_showcase_ = true;
        mega_lights_.clear();
        mega_fixtures_.clear();

        // Dramatic Twilight/Night City Sky so hundreds of dynamic lights, IES fans & Rect neon billboards POP!
        sky.preset_id = 3;
        sky.sky_gain = 1.0f;   // FIXED: deterministic night-city sky
        sky.sun_hour = 17.5f;
        sky.sun_intensity = 0.24f;
        sky.sun_color = {0.50f, 0.68f, 1.0f};
        sky.sky_zenith = {0.005f, 0.014f, 0.058f};
        sky.sky_horizon = {0.022f, 0.044f, 0.115f};
        sky.ground_color = {0.032f, 0.040f, 0.068f};
        sky.ambient = 0.34f;
        sky.fog_density = 0.00028f;
        sky.exposure = 0.86f;
        sky.bloom = 0.18f;
        sky.saturation = 1.10f;

        const std::array<Vec3, 6> pal = {{
            {1.00f, 0.68f, 0.26f}, // 0: Warm Sodium
            {0.85f, 0.94f, 1.00f}, // 1: Crisp LED
            {0.10f, 0.88f, 1.00f}, // 2: Neon Cyan
            {1.00f, 0.16f, 0.62f}, // 3: Hot Magenta
            {1.00f, 0.52f, 0.12f}, // 4: Amber Gold
            {0.14f, 1.00f, 0.52f}, // 5: Neon Emerald
        }};

        auto add_fixture_orb = [&](const Vec3& pos, f32 rad, usize mat_i) {
            renderer::WorldDrawItem it;
            it.mesh = m_light_;
            it.material = emissive_mats_[mat_i % emissive_mats_.size()];
            it.transform = math::translate(pos) * math::scale({rad, rad, rad});
            it.casts_shadow = false;
            mega_fixtures_.push_back(it);
        };
        auto add_fixture_rect = [&](const Vec3& pos, const Vec3& normal, const Vec3& up_axis, f32 hw, f32 hh, usize mat_i) {
            const Vec3 z = math::normalize(normal);
            const Vec3 x = math::normalize(math::cross(up_axis, z));
            const Vec3 y = math::cross(z, x);
            Mat4 m = Mat4::identity();
            m.m[0][0] = x.x * hw; m.m[0][1] = x.y * hw; m.m[0][2] = x.z * hw;
            m.m[1][0] = y.x * hh; m.m[1][1] = y.y * hh; m.m[1][2] = y.z * hh;
            m.m[2][0] = z.x;      m.m[2][1] = z.y;      m.m[2][2] = z.z;
            m.m[3][0] = pos.x;    m.m[3][1] = pos.y;    m.m[3][2] = pos.z;
            renderer::WorldDrawItem it;
            it.mesh = m_rect_panel_;
            it.material = emissive_mats_[mat_i % emissive_mats_.size()];
            it.transform = m;
            it.casts_shadow = false;
            mega_fixtures_.push_back(it);
        };

        if (clay_scene) {
            // Curated Architectural Courtyard Lights cleanly positioned in open courtyard air (left wall = -1.90/-2.17, right wall = +2.06/+3.22)!
            // 0. Hero warm wrought-iron lantern tucked directly beneath the actual hanging lantern bell (-1.82, 1.96, 6.02)!
            {
                renderer::SceneLight ln;
                ln.type = renderer::LightType::Point;
                ln.ies = renderer::IesProfile::LanternCage;
                ln.position = {-1.82f, 1.96f, 6.02f};
                ln.direction = {0.0f, -1.0f, 0.0f};
                ln.color = pal[0];
                ln.intensity = 16.0f;
                ln.range = 8.5f;
                ln.radius = 0.10f;
                mega_lights_.push_back(ln);
                add_fixture_orb(ln.position, 0.22f, 0u);
            }
            for (int i = -5; i <= 4; ++i) {
                const f32 z = static_cast<f32>(i) * 3.2f - 1.2f;
                const f32 side = (i & 1) ? 1.0f : -1.0f;
                const f32 x = (side < 0.0f) ? -1.62f : 1.95f;
                const f32 y = ground_height_at(x, z) + 3.05f;
                renderer::SceneLight sl;
                sl.type = renderer::LightType::Point;
                sl.ies = (i % 3 == 0) ? renderer::IesProfile::StarburstWall : renderer::IesProfile::StreetLamp;
                sl.position = {x, y, z};
                sl.direction = {0.0f, -1.0f, 0.0f};
                const usize ci = (i & 1) ? 0u : 1u;
                sl.color = pal[ci];
                sl.intensity = 13.0f;
                sl.range = 9.0f;
                sl.radius = 0.14f;
                mega_lights_.push_back(sl);
                add_fixture_orb(sl.position, 0.28f, ci);
            }
            // Dual-lobe ArchitecturalUp & StarburstWall sconces cleanly mounted 35cm off courtyard walls (ZERO wall clipping!)
            for (int i = -5; i <= 3; ++i) {
                for (f32 s : {-1.0f, 1.0f}) {
                    const f32 z = static_cast<f32>(i) * 3.4f - 1.0f;
                    const f32 x = (s < 0.0f) ? -1.68f : 2.15f;
                    const f32 y = ground_height_at(x, z) + 1.85f;
                    renderer::SceneLight sl;
                    sl.type = renderer::LightType::Point;
                    sl.ies = ((i & 1) == 0) ? renderer::IesProfile::ArchitecturalUp : renderer::IesProfile::StarburstWall;
                    sl.position = {x, y, z};
                    sl.direction = {0.0f, -1.0f, 0.0f};
                    const usize ci = (s > 0.0f) ? 4u : 2u;
                    sl.color = pal[ci];
                    sl.intensity = 9.5f;
                    sl.range = 7.5f;
                    sl.radius = 0.09f;
                    mega_lights_.push_back(sl);
                    add_fixture_orb(sl.position, 0.20f, ci);
                }
            }
            // Sleek Rectangular Area Light Neon Bars cleanly inside the courtyard (sharp Rect specular on puddles!)
            for (int i = -4; i <= 2; ++i) {
                const f32 z = static_cast<f32>(i) * 3.8f - 1.5f;
                const f32 s = (i & 1) ? -1.0f : 1.0f;
                const f32 x = (s < 0.0f) ? -1.68f : 2.25f;
                const f32 y = ground_height_at(x, z) + 2.35f;
                const usize ci = 2u + static_cast<usize>((i + 10) % 4);
                renderer::SceneLight rl;
                rl.type = renderer::LightType::Rect;
                rl.ies = renderer::IesProfile::SoftFlood;
                rl.position = {x, y, z};
                rl.direction = {-s, -0.22f, 0.0f};
                rl.up = {0.0f, 1.0f, 0.0f};
                rl.color = pal[ci];
                rl.intensity = 14.0f;
                rl.range = 8.5f;
                rl.radius = 0.65f;
                rl.height = 0.15f;
                mega_lights_.push_back(rl);
                add_fixture_rect(rl.position, rl.direction, rl.up, rl.radius, rl.height, ci);
            }
            // Focused MuseumSpot pools down the courtyard road
            for (int i = -4; i <= 3; ++i) {
                const f32 z = static_cast<f32>(i) * 3.6f - 1.0f;
                const f32 y = ground_height_at(0.0f, z) + 4.4f;
                renderer::SceneLight sp;
                sp.type = renderer::LightType::Spot;
                sp.ies = renderer::IesProfile::MuseumSpot;
                sp.position = {0.0f, y, z};
                sp.direction = {0.0f, -1.0f, 0.0f};
                sp.color = pal[(i & 1) ? 0u : 3u];
                sp.intensity = 22.0f;
                sp.range = 9.0f;
                sp.radius = 0.14f;
                sp.inner_angle_deg = 16.0f;
                sp.outer_angle_deg = 34.0f;
                mega_lights_.push_back(sp);
            }
        } else if (blank_scene) {
            // 320-Light Cyberpunk / Architectural Night City Grid centered around the camera / city avenues!
            const f32 cx = std::round(anchor_pos.x / 10.0f) * 10.0f;
            const f32 cz = std::round(anchor_pos.z / 10.0f) * 10.0f;
            const f32 base_y = std::min(ground_height_at(cx, cz), std::max(0.0f, anchor_pos.y - 2.0f));
            // 1. 128 StreetLamps (Type III Batwing Cobrahead IES) across 8x8 city blocks (2 lanes per grid node)
            for (int gz = -4; gz < 4; ++gz) {
                for (int gx = -4; gx < 4; ++gx) {
                    const f32 bx = cx + static_cast<f32>(gx) * 18.0f;
                    const f32 bz = cz + static_cast<f32>(gz) * 18.0f;
                    for (int lane = 0; lane < 2; ++lane) {
                        const f32 ox = (lane == 0) ? -5.8f : 5.8f;
                        const f32 oz = (lane == 0) ? -4.2f : 4.2f;
                        const usize ci = ((gx + gz + lane) & 1) ? 0u : 1u;
                        renderer::SceneLight sl;
                        sl.type = renderer::LightType::Point;
                        sl.ies = renderer::IesProfile::StreetLamp;
                        sl.position = {bx + ox, base_y + 5.8f, bz + oz};
                        sl.direction = {0.0f, -1.0f, 0.0f};
                        sl.color = pal[ci];
                        sl.intensity = 42.0f;
                        sl.range = 24.0f;
                        sl.radius = 0.22f;
                        mega_lights_.push_back(sl);
                        add_fixture_orb(sl.position, 0.65f, ci);
                    }
                }
            }
            // 2. 96 Neon Storefront & Skyscraper Rect Area Billboards (Cyan, Magenta, Amber, Emerald!)
            for (int gz = -4; gz < 4; ++gz) {
                for (int gx = -3; gx < 3; ++gx) {
                    for (int tier = 0; tier < 2; ++tier) {
                        const f32 bx = cx + static_cast<f32>(gx) * 20.0f + ((tier == 0) ? -7.2f : 7.2f);
                        const f32 bz = cz + static_cast<f32>(gz) * 18.0f + ((tier == 0) ? 3.5f : -3.5f);
                        const f32 by_pos = base_y + (tier == 0 ? 3.4f : 11.5f);
                        const usize ci = 2u + static_cast<usize>((std::abs(gx * 3 + gz * 5 + tier)) % 4);
                        const f32 nx = (tier == 0) ? 1.0f : -1.0f;
                        renderer::SceneLight rl;
                        rl.type = renderer::LightType::Rect;
                        rl.ies = renderer::IesProfile::SoftFlood;
                        rl.position = {bx, by_pos, bz};
                        rl.direction = {nx, -0.12f, 0.0f};
                        rl.up = {0.0f, 1.0f, 0.0f};
                        rl.color = pal[ci];
                        rl.intensity = (tier == 0) ? 38.0f : 56.0f;
                        rl.range = (tier == 0) ? 22.0f : 28.0f;
                        rl.radius = (tier == 0) ? 2.2f : 3.2f;
                        rl.height = (tier == 0) ? 0.85f : 1.35f;
                        mega_lights_.push_back(rl);
                        add_fixture_rect(rl.position, rl.direction, rl.up, rl.radius, rl.height, ci);
                    }
                }
            }
            // 3. 64 Architectural Dual-Lobe & Starburst Wall-Washers up the skyscraper facades!
            for (int gz = -4; gz < 4; ++gz) {
                for (int gx = -2; gx < 2; ++gx) {
                    for (int side = 0; side < 2; ++side) {
                        const f32 bx = cx + static_cast<f32>(gx) * 24.0f + (side == 0 ? -8.5f : 8.5f);
                        const f32 bz = cz + static_cast<f32>(gz) * 18.0f;
                        const usize ci = (side == 0) ? 4u : 2u;
                        renderer::SceneLight sl;
                        sl.type = renderer::LightType::Point;
                        sl.ies = ((gx + gz) & 1) ? renderer::IesProfile::ArchitecturalUp : renderer::IesProfile::StarburstWall;
                        sl.position = {bx, base_y + 7.2f, bz};
                        sl.direction = {0.0f, -1.0f, 0.0f};
                        sl.color = pal[ci];
                        sl.intensity = 34.0f;
                        sl.range = 20.0f;
                        sl.radius = 0.18f;
                        mega_lights_.push_back(sl);
                        add_fixture_orb(sl.position, 0.45f, ci);
                    }
                }
            }
            // 4. 32 Intersection Spotlights (MuseumSpot / Headlight IES)
            for (int gz = -4; gz < 4; ++gz) {
                for (int gx = -2; gx < 2; ++gx) {
                    const f32 bx = cx + static_cast<f32>(gx) * 22.0f;
                    const f32 bz = cz + static_cast<f32>(gz) * 20.0f;
                    const usize ci = ((gx + gz) & 1) ? 1u : 3u;
                    renderer::SceneLight sp;
                    sp.type = renderer::LightType::Spot;
                    sp.ies = ((gx + gz) & 1) ? renderer::IesProfile::MuseumSpot : renderer::IesProfile::Headlight;
                    sp.position = {bx, base_y + 9.5f, bz};
                    sp.direction = {0.0f, -1.0f, 0.0f};
                    sp.color = pal[ci];
                    sp.intensity = 60.0f;
                    sp.range = 26.0f;
                    sp.radius = 0.16f;
                    sp.inner_angle_deg = 18.0f;
                    sp.outer_angle_deg = 42.0f;
                    mega_lights_.push_back(sp);
                }
            }
        } else {
            // 128 Atmospheric Village Lights (Wrought-Iron LanternCage IES, Stone Wall Starbursts & Market Rect Stalls!)
            for (int gz = -8; gz < 8; ++gz) {
                for (int gx = -4; gx < 4; ++gx) {
                    const f32 x = static_cast<f32>(gx) * 5.2f + ((gz & 1) ? 1.4f : -1.4f);
                    const f32 z = static_cast<f32>(gz) * 4.5f;
                    const f32 y = ground_height_at(x, z) + 2.6f;
                    const usize ci = static_cast<usize>((std::abs(gx + gz * 3)) % 6);
                    renderer::SceneLight sl;
                    if ((gx + gz) % 5 == 0) {
                        sl.type = renderer::LightType::Rect;
                        sl.ies = renderer::IesProfile::SoftFlood;
                        sl.direction = {x > 0.0f ? -1.0f : 1.0f, -0.25f, 0.0f};
                        sl.radius = 1.1f;
                        sl.height = 0.45f;
                        sl.intensity = 22.0f;
                        add_fixture_rect({x, y, z}, sl.direction, {0, 1, 0}, sl.radius, sl.height, ci);
                    } else if ((gx + gz) % 4 == 0) {
                        sl.type = renderer::LightType::Spot;
                        sl.ies = renderer::IesProfile::MuseumSpot;
                        sl.direction = {0.0f, -1.0f, 0.0f};
                        sl.intensity = 26.0f;
                        sl.inner_angle_deg = 18.0f;
                        sl.outer_angle_deg = 40.0f;
                        add_fixture_orb({x, y, z}, 0.42f, ci);
                    } else {
                        sl.type = renderer::LightType::Point;
                        sl.ies = ((gx + gz) & 1) ? renderer::IesProfile::LanternCage : renderer::IesProfile::StarburstWall;
                        sl.direction = {0.0f, -1.0f, 0.0f};
                        sl.intensity = 18.0f;
                        add_fixture_orb({x, y, z}, 0.42f, ci);
                    }
                    sl.position = {x, y, z};
                    sl.color = pal[ci];
                    sl.range = 15.0f;
                    mega_lights_.push_back(sl);
                }
            }
        }
        toast(std::format("NOVA MegaLights ON: {} Clustered Point/Spot/Rect/IES Lights (F9 to toggle)", mega_lights_.size()));
    }

    void push_mega_light_fixtures(std::vector<renderer::WorldDrawItem>& out) const {
        if (!megalights_showcase_ || mega_fixtures_.empty()) return;
        out.insert(out.end(), mega_fixtures_.begin(), mega_fixtures_.end());
    }

    [[nodiscard]] bool megalights_showcase_active() const noexcept { return megalights_showcase_; }

    // Apply live 360-degree Physical Dynamic Sky & Sun/Moon Lighting + ALL active 3D Clustered Lights!
    Vec3 swe_focus_{0.0f, 0.0f, 0.0f}; // camera position, set by main.cpp each frame
    f32 os_ui_scale_ = 1.0f;   // OS display scale, set by main.cpp each frame
    f32 ui_scale_pref_ = 1.0f; // Window > UI Scale (default: 100% crisp & readable)

    void apply_sky_and_lights(renderer::WorldSettings& s, bool flash_active = false, f32 dt = 1.0f / 60.0f) {
        if (sky.animate_day_cycle) {
            sky.sun_hour = std::fmod(sky.sun_hour + std::clamp(dt, 0.0f, 0.1f) * sky.day_cycle_speed + 24.0f, 24.0f);
        }
        // True 360-degree celestial sphere orbit:
        //   sun_hour in [0..24h]: 6h Sunrise (East) -> 12h Noon (Zenith) -> 18h Sunset (West) -> 0h Midnight (Moonlight)
        //   sun_azimuth in [0..360 deg]: full horizontal compass rotation around the scene!
        const f32 hour_ang = (sky.sun_hour - 12.0f) * (math::kPi / 12.0f);
        const f32 max_alt  = math::radians(std::clamp(sky.sun_tilt, 15.0f, 88.0f));
        const Vec3 sun_celestial = math::normalize(Vec3{
            std::sin(hour_ang),
            std::cos(hour_ang) * std::sin(max_alt),
            -std::cos(hour_ang) * std::cos(max_alt)
        });
        const f32 az_rad = math::radians(sky.sun_azimuth);
        const f32 ca = std::cos(az_rad), sa = std::sin(az_rad);
        const Vec3 sun_360 = math::normalize(Vec3{
            sun_celestial.x * ca - sun_celestial.z * sa,
            sun_celestial.y,
            sun_celestial.x * sa + sun_celestial.z * ca
        });
        const bool is_neutral_studio = (sky.preset_id == 4 || sky.preset_id == 5);
        const bool hdri_exclusive = hdri_studio_.active || !sky.hdri_path.empty();
        const bool use_360_auto = sky.dynamic_360_sky && !is_neutral_studio && !megalights_showcase_ && !hdri_exclusive;

        if (clay_scene && !use_360_auto) {
            const f32 dh = (sky.sun_hour - 17.35f) * 0.24f;
            const Vec3 clay_base = math::normalize(Vec3{0.76f, 0.39f, -0.48f});
            const f32 c = std::cos(dh), sn = std::sin(dh);
            s.sun_direction = math::normalize(Vec3{clay_base.x * c - clay_base.z * sn,
                                                   std::clamp(clay_base.y - dh * 0.14f, 0.10f, 0.85f),
                                                   clay_base.x * sn + clay_base.z * c});
        } else if (sun_360.y >= -0.145f) {
            // Preserve true signed solar elevation down to -8.3 deg so Hillaire's Ozone belt renders exact
            // deep indigo-violet zenith + rose-pink twilight horizon before switching to the opposite Full Moon!
            s.sun_direction = sun_360;
        } else {
            // Astronomical Night: 360-degree opposite Full Moon becomes the active directional shadow-casting key light!
            s.sun_direction = math::normalize(Vec3{-sun_360.x, std::max(-sun_360.y, 0.18f), -sun_360.z});
        }

        if (use_360_auto) {
            // Smooth physically calibrated 24h atmospheric curves driven purely by solar elevation sin(el) = sun_360.y!
            const f32 el = sun_360.y; // [-1 .. +1]
            auto ss = [](f32 e0, f32 e1, f32 x) noexcept -> f32 {
                const f32 t = std::clamp((x - e0) / std::max(e1 - e0, 1e-4f), 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            };
            const f32 day_high   = ss(0.24f, 0.62f, el);  // crisp midday
            const f32 golden     = ss(0.03f, 0.28f, el);  // warm golden hour
            const f32 sunset     = ss(-0.04f, 0.06f, el); // fiery sunset/dawn
            const f32 twilight   = ss(-0.145f, -0.02f, el); // Hillaire violet/rose twilight

            // Sun / Moon key color: Midnight silver-blue -> Rose Twilight -> Fiery Sunset -> Warm Golden -> Rich 5000K Daylight
            Vec3 sc = math::lerp(Vec3{0.54f, 0.70f, 1.00f}, Vec3{0.82f, 0.42f, 0.56f}, twilight);
            sc = math::lerp(sc, Vec3{1.00f, 0.48f, 0.19f}, sunset);
            sc = math::lerp(sc, Vec3{1.00f, 0.82f, 0.56f}, golden);
            sc = math::lerp(sc, Vec3{1.00f, 0.89f, 0.74f}, day_high);

            // Zenith: Deep Starry Midnight -> Ozone Violet Twilight -> Deep Cobalt -> Vibrant Azure Day
            Vec3 sz = math::lerp(Vec3{0.005f, 0.012f, 0.044f}, Vec3{0.05f, 0.06f, 0.24f}, twilight);
            sz = math::lerp(sz, Vec3{0.06f, 0.13f, 0.42f}, sunset);
            sz = math::lerp(sz, Vec3{0.11f, 0.28f, 0.70f}, golden);
            sz = math::lerp(sz, Vec3{0.11f, 0.31f, 0.76f}, day_high);

            // Horizon: Midnight Indigo -> Rose-Pink Twilight -> Fiery Sunset -> Warm Horizon -> Airy Day
            Vec3 sh = math::lerp(Vec3{0.018f, 0.034f, 0.080f}, Vec3{0.55f, 0.28f, 0.42f}, twilight);
            sh = math::lerp(sh, Vec3{0.86f, 0.42f, 0.22f}, sunset);
            sh = math::lerp(sh, Vec3{0.54f, 0.64f, 0.84f}, golden);
            sh = math::lerp(sh, Vec3{0.48f, 0.68f, 0.90f}, day_high);

            // Ground bounce + ambient fill
            Vec3 gc = math::lerp(Vec3{0.025f, 0.034f, 0.056f}, Vec3{0.22f, 0.14f, 0.18f}, twilight);
            gc = math::lerp(gc, Vec3{0.34f, 0.22f, 0.14f}, sunset);
            gc = math::lerp(gc, Vec3{0.34f, 0.30f, 0.25f}, golden);

            // Direct sun smoothly extinguishes below horizon (twilight is lit purely by live violet/rose SkyLight!)
            // Balanced 5:1 sun-to-sky ratio keeps sunlit pavement rich & textured while shadowed canyons stay luminous!
            const f32 sun_above = ss(-0.02f, 0.04f, el);
            const f32 moon_active = 1.0f - ss(-0.15f, -0.14f, el);
            const f32 day_sun_i = math::lerp(2.60f, math::lerp(3.55f, 3.35f, day_high), golden) * sun_above;
            const f32 sun_i = std::max(day_sun_i, moon_active * 0.28f);
            const f32 amb_i = math::lerp(0.28f, math::lerp(0.56f, math::lerp(0.72f, 0.82f, golden), sunset), twilight);

            sky.sun_color = sc;
            sky.sky_zenith = sz;
            sky.sky_horizon = sh;
            sky.ground_color = gc;
            sky.sun_intensity = sun_i;
            sky.ambient = amb_i;
        }
        s.sun_color = sky.sun_color;
        s.sun_intensity = sky.sun_intensity;
        s.sky_zenith = sky.sky_zenith;
        s.sky_horizon = sky.sky_horizon;
        s.ground_color = sky.ground_color;
        s.ambient = sky.ambient;
        s.fog_density = sky.fog_density;
        s.exposure = sky.exposure;
        s.sky_gain = sky.sky_gain;
        s.atmo_air = sky.atmo_air;
        s.atmo_dust = sky.atmo_dust;
        s.atmo_ozone = sky.atmo_ozone;
        s.cloud_coverage = sky.cloud_coverage;
        s.cloud_size = sky.cloud_size;
        s.cloud_spread = sky.cloud_spread;
        s.cloud_altitude = sky.cloud_altitude;
        s.cloud_density = sky.cloud_density;
        s.bloom = sky.bloom;
        s.saturation = sky.saturation;
        s.contact_ao = sky.contact_ao_strength;
        s.weather_edge_wear = sky.weather_edge_wear;
        s.weather_rain_streaks = sky.weather_rain_streaks;
        s.weather_ground_dirt = sky.weather_ground_dirt;
        s.weather_cavity_grime = sky.weather_cavity_grime;
        // Imported files are exposure-calibrated; procedural HDRI Studio domes are authored at engine scale already.
        s.hdri_intensity = sky.hdri_intensity * (hdri_studio_.active ? 1.0f : sky.hdri_calibration);
        s.hdri_rotation_deg = sky.hdri_rotation_deg;
        s.hdri_backdrop_blur = sky.hdri_backdrop_blur;
        s.hdri_bg_brightness = sky.hdri_bg_brightness;
        s.sun_angular_radius = std::clamp(sky.sun_softness, 0.00465f, 0.20f);
        s.rt_shadow_samples = static_cast<u32>(std::clamp(std::lround(sky.shadow_samples), 1L, 16L));
        if (hdri_studio_.active) {
            if (hdri_studio_.sync_key_sun) {
                const f32 rot_r = math::radians(sky.hdri_rotation_deg);
                const f32 cr = std::cos(rot_r);
                const f32 sr = std::sin(rot_r);
                const Vec3 kd = hdri_studio_.key_dir;
                s.sun_direction = math::normalize(Vec3{
                    kd.x * cr + kd.z * sr,
                    std::max(kd.y, 0.08f),
                    -kd.x * sr + kd.z * cr
                });
                s.sun_color = hdri_studio_.key_color;
                s.sun_intensity = hdri_studio_.key_sun_intensity;
                s.sun_angular_radius = std::clamp(hdri_studio_.key_softness_rad, 0.01f, 0.20f);
            } else {
                // Pure HDRI Studio softbox lighting: suppress the outdoor procedural sun completely!
                s.sun_intensity = 0.0f;
            }
        }
        s.post_pro.auto_exposure = sky.auto_exposure;
        s.post_pro.lumina_living = sky.lumina_living;
        s.post_pro.temperature = sky.temperature;
        s.post_pro.tint = sky.tint;
        s.post_pro.contrast = sky.contrast;
        s.post_pro.shadow_lift = sky.shadow_lift;
        s.post_pro.tonemap_mode = static_cast<u8>(std::clamp(sky.tonemap_mode, 0, 3));
        s.water = water_settings;
        s.water_fx = water_fx_packed_;
        // ---- NOVA Prism dielectric media (glass / liquid / ice / cork)
        s.glass_ior = ui_glass_ior_;
        s.glass_absorption = ui_glass_abs_;
        s.glass_roughness = ui_glass_rough_;
        s.glass_dispersion = ui_glass_disp_;
        s.liquid_ior = ui_liquid_ior_;
        s.liquid_absorption = ui_liquid_abs_;
        s.bubble_density = ui_bubbles_;
        s.ice_frost = ui_ice_frost_;
        s.liquid_tint = ui_tint_;
        if (bottle_entity_ >= 0 && bottle_entity_ < static_cast<int>(entities.size()) &&
            entities[static_cast<usize>(bottle_entity_)].mesh.id == m_bottle_.id) {
            const auto& B = entities[static_cast<usize>(bottle_entity_)];
            const f32 us = std::max({std::abs(B.scale.x), std::abs(B.scale.y), std::abs(B.scale.z), 1e-4f});
            const Mat4 Rinv = math::rotate({0, 0, 1}, -math::radians(B.rotation_deg.z))
                            * math::rotate({1, 0, 0}, -math::radians(B.rotation_deg.x))
                            * math::rotate({0, 1, 0}, -math::radians(B.rotation_deg.y));
            // Rotation + translation only: local space is in WORLD METRES so that
            // liquid_march() distances equal world distances (no scale conversion).
            s.bottle_inv = Rinv * math::translate(B.position * -1.0f);
            s.bottle_dims = {liquid_cfg_.inner_radius * us, liquid_cfg_.inner_height * us,
                             0.290f * us, us};
            s.liquid_fill = liquid_sim_.fill();
            const auto a = liquid_sim_.mode_amps();
            const f32 k = ui_wave_amp_ * us;
            s.liquid_wave  = {a[0] * k, a[1] * k, a[2] * k, a[3] * k};
            const auto lt = liquid_sim_.tilt();
            s.liquid_wave2 = {a[4] * k, a[5] * k, lt.x, lt.y};
        } else if (rose_active_ || rose_prop_live_) {
            // Supply physical flacon scale & diameter to Beer-Lambert liquid_sigma() & glass absorption
            // while keeping liquid_fill = 0 so the analytic cylinder stays OFF (we use our exact 3D dynamic mesh!).
            f32 rsc = rose_scale_;
            if (!rose_active_ && rose_prop_live_ &&
                rose_body_idx_[3] >= 0 && rose_body_idx_[3] < static_cast<int>(entities.size())) {
                const auto& fl = entities[static_cast<usize>(rose_body_idx_[3])];
                rsc = std::max({std::abs(fl.scale.x), std::abs(fl.scale.y), std::abs(fl.scale.z), 0.05f});
            }
            s.liquid_fill = 0.0f;
            s.bottle_dims = {0.85f * rsc, 1.25f * rsc, 1.85f * rsc, rsc * 8.0f};
            s.bottle_inv = math::Mat4::identity();
            s.liquid_wave = {0, 0, 0, 0};
            s.liquid_wave2 = {0, 0, 0, 0};
        } else {
            s.liquid_fill = 0.0f;
            s.bottle_dims = {0, 0, 0, 0};
            s.bottle_inv = math::Mat4::identity();
            s.liquid_wave = {0, 0, 0, 0};
            s.liquid_wave2 = {0, 0, 0, 0};
        }
        const bool use_lens_fx = editor_mode ? camera_rig.pilot_camera : camera_rig.apply_in_play_mode;
        s.camera_lens = use_lens_fx ? camera_rig.lens : renderer::CameraLensSettings{};
        if (use_lens_fx && s.camera_lens.dof_strength > 0.001f) {
            // Use 100% pixel-exact GPU depth-buffer focus whenever Auto-Focus (AF-C), Focus Wand, or 3D AF Lock is active!
            s.camera_lens.gpu_auto_focus = camera_rig.auto_focus || camera_rig.focus_pick_mode || camera_rig.focus_point_locked;
            s.camera_lens.focus_uv = camera_rig.focus_point_uv;
        } else {
            s.camera_lens.gpu_auto_focus = false;
        }
        s.viewport_shading = editor_mode ? viewport_shading : renderer::ViewportShading::Lit;
        s.clay_override = editor_mode && (left_vp_shading_mode == 3u);
        const bool use_sub_rect = (editor_mode || !play_fullscreen) && ui_visible && !project_hub &&
                                  (!viewport_maximized || viewport_layout != ViewportLayout::Single);
        s.viewport_rect = (use_sub_rect &&
                           main_viewport_rect.z > 64.0f && main_viewport_rect.w > 64.0f)
                              ? main_viewport_rect
                              : Vec4{0.0f, 0.0f, 0.0f, 0.0f};

        // Push GPU Volumetric Fire / Smoke / Shockwave Dust / Missile Trail + ExplosionSystem HDR Sparks & Embers!
        s.particles.clear();
        strike_vfx_.emit_to(s.particles);
        for (const auto& ep : explosion_sys_.particles()) {
            if (!ep.active || ep.lifetime <= 1e-4f) continue;
            renderer::WorldSettings::VolumetricParticle vp{};
            vp.position = ep.position;
            const bool is_debris = (ep.kind == physics::ExplosionParticleKind::Debris);
            vp.radius = is_debris ? std::max(ep.size * 3.2f, 0.06f)   // chunk of rubble drawn as a cut-out shard
                                  : std::max(ep.size * 2.2f, 0.05f); // spark / ember (was a 14 cm floor -> fat blobs)
            vp.color = {ep.color.x, ep.color.y, ep.color.z, std::clamp(ep.color.w, 0.0f, 1.0f)};
            vp.heat = (ep.kind == physics::ExplosionParticleKind::Debris) ? 0.15f : 1.35f;
            vp.age = std::clamp(ep.age / ep.lifetime, 0.0f, 1.0f);
            vp.seed = ep.seed * 12.75f; // stable per particle (the old position-derived seed flickered and was UB for x < 0)
            vp.kind = is_debris ? 3.0f + 0.1f * static_cast<f32>(ep.material) : 0.0f; // 3.x = procedural debris shard, .x = material
            s.particles.push_back(vp);
        }
        emit_houdini_dust_to(s.particles);
        if (rose_active_ || rose_prop_live_) rose_mist_.emit_to(s.particles);
        for (const auto& sp : emitter_sparks_) {
            renderer::WorldSettings::VolumetricParticle vp{};
            vp.position = sp.pos;
            vp.radius = sp.radius;
            const f32 fade = std::clamp(1.0f - (sp.age / std::max(sp.max_age, 1e-3f)), 0.0f, 1.0f);
            vp.color = {sp.color.x, sp.color.y, sp.color.z, fade};
            vp.heat = 1.45f;
            vp.age = std::clamp(sp.age / std::max(sp.max_age, 1e-3f), 0.0f, 1.0f);
            vp.seed = sp.seed;
            vp.kind = 0.0f;
            s.particles.push_back(vp);
        }
        for (const auto& sp : dis_mist_particles_) {
            renderer::WorldSettings::VolumetricParticle vp{};
            vp.position = sp.pos;
            vp.radius = sp.radius;
            const f32 fade = std::clamp(1.0f - (sp.age / std::max(sp.max_age, 1e-3f)), 0.0f, 1.0f);
            vp.color = {sp.color.x, sp.color.y, sp.color.z, fade * 0.48f};
            vp.heat = 0.25f;
            vp.age = std::clamp(sp.age / std::max(sp.max_age, 1e-3f), 0.0f, 1.0f);
            vp.seed = sp.seed;
            vp.kind = 1.0f; // soft volumetric mist/smoke cloud
            s.particles.push_back(vp);
        }

        // WP1: GPU Spectral Ocean (FFT, bindings 35-38) + Interactive Shallow Water (SWE, bindings 39-42)
        // Gate both GPU water simulations when no visible Water entity exists in the scene (0.00 ms idle cost!)
        bool has_visible_water = false;
        s.ocean_sea_level = 0.0f;
        const CraftEntity* water_ent = nullptr;
        for (const auto& we : entities) {
            if (we.visible && we.kind == EntityKind::Water) {
                s.ocean_sea_level = we.position.y;
                has_visible_water = true;
                water_ent = &we;
                break;
            }
        }
        s.gpu_ocean_enabled = gpu_ocean_enabled_ && has_visible_water;
        s.ocean_params = studio_ocean_params_;
        if (water_ent != nullptr) {
            // Fetch-limit the FFT spectrum to the size of THIS water body. Wind can only build waves over the
            // distance it blows across the water: an open-sea preset (default 300 km fetch -> ~2 m swells)
            // applied to a 14 m pool made the whole surface heave above the rim and drain below the floor.
            // JONSWAP is fetch-limited, so a 14 m basin now gets centimetre ripples; open water is unchanged.
            const CraftEntity& fe = *water_ent;
            const Mat4 FR = fe.rotation_matrix();
            const Vec3 fx = math::transform_point(FR, Vec3{fe.half_extents.x * std::abs(fe.scale.x), 0.0f, 0.0f});
            const Vec3 fz = math::transform_point(FR, Vec3{0.0f, 0.0f, fe.half_extents.z * std::abs(fe.scale.z)});
            const f32 span_m = 2.0f * std::max(std::abs(fx.x) + std::abs(fz.x), std::abs(fx.z) + std::abs(fz.z));
            s.ocean_params.fetch_km = std::min(s.ocean_params.fetch_km, std::max(span_m, 1.0f) * 0.001f);
        }
        s.gpu_swe_enabled = gpu_swe_enabled_ && has_visible_water;

        // NOVA Smart Focus / Posing Volume PT (priority path-tracing cone/sphere for low GPU cost)
        s.smart_volume_pt       = render_controls.nextgen_smart_vol;
        s.smart_volume_mode     = render_controls.nextgen_smart_vol_mode;
        s.smart_volume_radius   = std::clamp(render_controls.nextgen_smart_vol_radius, 1.5f, 100.0f);
        s.smart_volume_cone_deg = std::clamp(render_controls.nextgen_smart_vol_cone, 20.0f, 360.0f);
        s.smart_volume_boost_2x = render_controls.nextgen_smart_vol_2x;
        s.smart_volume_preview  = render_controls.nextgen_smart_vol_preview;
        if (!editor_mode && pawn_sys_.animator.has_character()) {
            s.smart_volume_anchor = pawn_sys_.state.feet_pos + Vec3{0.0f, 1.1f, 0.0f};
        } else if (selected >= 0 && static_cast<usize>(selected) < entities.size()) {
            s.smart_volume_anchor = entities[static_cast<usize>(selected)].world_center();
        } else if (pawn_sys_.animator.has_character()) {
            s.smart_volume_anchor = pawn_sys_.state.feet_pos + Vec3{0.0f, 1.1f, 0.0f};
        } else {
            s.smart_volume_anchor = Vec3{0.0f, 1.0f, 0.0f};
        }
        if (water_ent != nullptr) {
            // Fit the shallow-water grid to THIS water body instead of the default 128 m x 128 m coast
            // (256 x 256 cells): a pool then costs ~100x fewer cells. Cell count is quantised to 16 so
            // moving / scaling the water only rebuilds the GPU grid occasionally.
            const CraftEntity& we = *water_ent;
            const Mat4 R = we.rotation_matrix();
            const Vec3 hx = math::transform_point(R, Vec3{we.half_extents.x * std::abs(we.scale.x), 0.0f, 0.0f});
            const Vec3 hz = math::transform_point(R, Vec3{0.0f, 0.0f, we.half_extents.z * std::abs(we.scale.z)});
            const f32 ext_x = std::max(std::abs(hx.x) + std::abs(hz.x), 1.0f); // world AABB half size
            const f32 ext_z = std::max(std::abs(hx.z) + std::abs(hz.z), 1.0f);
            const Vec3 c = we.world_center();
            physics::ShallowWaterConfig& sw = s.swe_config;
            sw.cell_size = std::clamp(2.0f * std::max(ext_x, ext_z) / 96.0f, 0.12f, 0.5f);
            const f32 margin = 4.0f * sw.cell_size; // absorbing sponge outside the visible surface
            auto cells = [&](f32 half) {
                const u32 n = static_cast<u32>(std::ceil((2.0f * half + 2.0f * margin) / sw.cell_size));
                return std::clamp((n + 15u) & ~15u, 16u, 256u);
            };
            // Cost budget: at most 96 x 96 cells (~0.6 ms). Water larger than that (open sea, lakes) gets a
            // 96-cell window (48 m at 0.5 m cells) that follows the camera, clamped inside the water and
            // snapped to 8-cell steps; the renderer scrolls the simulation state by whole cells, so wakes
            // and foam stay put in the world while the window moves.
            constexpr u32 kMaxCells = 96u;
            sw.nx = std::min(cells(ext_x), kMaxCells);
            sw.nz = std::min(cells(ext_z), kMaxCells);
            auto place = [&](f32 centre, f32 half, f32 focus, u32 n) {
                const f32 win = static_cast<f32>(n) * sw.cell_size;
                if (win >= 2.0f * half + 2.0f * margin) return centre - 0.5f * win; // whole body fits
                const f32 lo = centre - half - margin, hi = centre + half + margin - win;
                const f32 snap = 8.0f * sw.cell_size;
                const f32 o = std::floor((focus - 0.5f * win) / snap + 0.5f) * snap;
                // Keep the origin on the world cell lattice even when clamped to the water's edge: the renderer
                // scrolls the GPU state by whole cells, so a fractional move would slowly misalign wakes/foam.
                const f32 oc = std::clamp(o, lo, std::max(lo, hi));
                return std::round(oc / sw.cell_size) * sw.cell_size;
            };
            sw.origin = {place(c.x, ext_x, swe_focus_.x, sw.nx), place(c.z, ext_z, swe_focus_.z, sw.nz)};
            sw.sea_level = we.position.y;
            sw.sponge_cells = 4;
            sw.max_substeps = 8; // a frame budget: beyond this the last sub-step absorbs the rest (stable)
        }

        // Push ALL visible Light entities + active F9 MegaLights Showcase lights into Clustered Forward+!
        if (!flash_active) {
            s.point_light_color = {0, 0, 0};
        }
        s.lights.clear();
        for (const auto& e : entities) {
            if (!e.visible || e.kind != EntityKind::PointLight) continue;
            const Mat4 rot = math::rotate({0, 1, 0}, math::radians(e.rotation_deg.y))
                           * math::rotate({1, 0, 0}, math::radians(e.rotation_deg.x))
                           * math::rotate({0, 0, 1}, math::radians(e.rotation_deg.z));
            const Vec3 local_dir = (e.light->type == renderer::LightType::Rect) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{0.0f, -1.0f, 0.0f};
            const Vec3 local_up = (e.light->type == renderer::LightType::Rect) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
            auto rot_dir = [&](const Vec3& v) -> Vec3 {
                return math::normalize(Vec3{rot.m[0][0] * v.x + rot.m[1][0] * v.y + rot.m[2][0] * v.z,
                                            rot.m[0][1] * v.x + rot.m[1][1] * v.y + rot.m[2][1] * v.z,
                                            rot.m[0][2] * v.x + rot.m[1][2] * v.y + rot.m[2][2] * v.z});
            };
            renderer::SceneLight sl;
            sl.type = e.light->type;
            sl.ies = e.light->ies;
            sl.position = e.position;
            sl.direction = rot_dir(local_dir);
            sl.up = rot_dir(local_up);
            sl.color = e.light->color;
            sl.intensity = e.light->intensity;
            sl.range = e.light->range;
            sl.radius = e.light->radius;
            sl.height = e.light->height;
            sl.inner_angle_deg = e.light->inner_deg;
            sl.outer_angle_deg = e.light->outer_deg;
            sl.casts_shadow = e.light->shadows;
            s.lights.push_back(sl);
        }
        if (megalights_showcase_ && !mega_lights_.empty()) {
            s.lights.insert(s.lights.end(), mega_lights_.begin(), mega_lights_.end());
        }
    }

    [[nodiscard]] std::string project_source_reference(const std::string& source) const {
        if (source.empty() || !project_active || current_project_root.empty()) return source;
        const std::filesystem::path p(source);
        if (!p.is_absolute()) return p.generic_string();
        const auto rel = p.lexically_normal().lexically_relative(current_project_root.lexically_normal());
        if (!rel.empty() && *rel.begin() != "..") return rel.generic_string();
        return source;
    }

    [[nodiscard]] std::filesystem::path resolve_scene_source(const std::string& source,
                                                              const std::filesystem::path& scene_file) const {
        std::filesystem::path p(source);
        if (p.is_absolute()) return p;
        std::error_code ec;
        if (!asset_vfs_.root().empty()) {
            auto in_vfs = (asset_vfs_.root() / p).lexically_normal();
            if (std::filesystem::exists(in_vfs, ec)) return in_vfs;
        }
        if (project_active && !current_project_root.empty()) {
            auto in_project = (current_project_root / p).lexically_normal();
            if (std::filesystem::exists(in_project, ec)) return in_project;
        }
        return (scene_file.parent_path() / p).lexically_normal();
    }

    [[nodiscard]] std::filesystem::path project_asset_path(const std::filesystem::path& source) {
        if (!project_active || current_project_root.empty()) return source;
        std::error_code ec;
        const auto abs = std::filesystem::absolute(source, ec).lexically_normal();
        if (ec) return source;
        const auto rel = abs.lexically_relative(current_project_root.lexically_normal());
        if (!rel.empty() && *rel.begin() == "Assets") return abs;
        const std::string cache_key = abs.string();
        if (const auto it = project_asset_cache_.find(cache_key); it != project_asset_cache_.end()) return it->second;
        const auto asset_dir = current_project_root / "Assets";
        std::filesystem::create_directories(asset_dir, ec);
        if (ec) {
            toast("Could not create project Assets folder");
            return source;
        }

        std::string ext = abs.extension().string();
        for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        std::filesystem::path result;
        if (ext == ".gltf") {
            // Keep a glTF file together with its sibling buffers/textures so relative URIs continue to resolve.
            const std::string stem = abs.stem().string();
            for (u32 suffix = 1; suffix < 10000; ++suffix) {
                const auto folder = asset_dir / std::format("{}_package_{:02d}", stem, suffix);
                if (std::filesystem::exists(folder, ec)) continue;
                std::filesystem::copy(abs.parent_path(), folder,
                                      std::filesystem::copy_options::recursive, ec);
                if (!ec) {
                    result = folder / abs.filename();
                    break;
                }
                ec.clear();
            }
        } else {
            std::filesystem::path target = asset_dir / abs.filename();
            for (u32 suffix = 2; std::filesystem::exists(target, ec) && suffix < 10000; ++suffix) {
                target = asset_dir / std::format("{}_{}{}", abs.stem().string(), suffix, abs.extension().string());
            }
            ec.clear();
            std::filesystem::copy_file(abs, target, std::filesystem::copy_options::none, ec);
            if (!ec) result = target;
        }
        if (result.empty()) {
            toast("Could not copy model into project Assets");
            return source;
        }
        project_asset_cache_.emplace(cache_key, result);
        return result;
    }

