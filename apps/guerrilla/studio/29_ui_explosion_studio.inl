    // ============================================================================================================
    // NOVA EXPLOSION & FIRE STUDIO — AAA 128^3 WORLEY/PERLIN VOLUMETRIC EXPLOSIONS + CONTINUOUS 3D FIRE +
    //                                GPU VELOCITY-STRETCHED SPARKS/EMBERS/DEBRIS + TIMELINE SCRUBBER
    //   - Dual Engine Mode:
    //       1) AAA 128^3 Infinite-Res Procedural Volume (grounded cauliflower SDF, soot-crust-over-crevices,
    //          separate smoke/fire extinction, Mach-stem ground dust skirt, supersonic radial dirt ejecta jets,
    //          buried-mine sunlit soil geysers, dual-octave multi-scattering, internal fire illumination,
    //          unoccluded flash core, supersonic shockwave domes & pixel-exact NOVA scene-depth occlusion!)
    //       2) 3D GPU Navier-Stokes Fluid Grid (64^3 / 96^3 / 128^3 live solver)
    //   - Continuous 3D Volumetric Fire System (up to 8 live fires: Campfire, Oil Pool, Torch, Burning Wreck,
    //     Gas Jet, Chemical/Plasma) with rising embers, wind bending, post-blast lingering fire, dynamic
    //     flickering RT fire light & barrel cook-off!
    //   - Director Timeline Scrubber (Play/Pause, Loop, Scrub 0..10s, Slow-Mo 0.05x..1.0x) with deterministic
    //     fixed-step (1/120s) spark/ember/tumbling-debris physics + real terrain bounce!
    // ============================================================================================================

    struct AaaExplosionCurves {
        f32 R = 2.6f, cy = 1.9f;
        f32 heat = 1.0f, cover = 0.0f, fade = 1.0f, erode = 0.35f;
        f32 flash = 0.0f, Rd = 4.5f, dustH = 0.4f, dustFade = 0.0f;
        f32 glow = 0.0f, jetLen = 0.0f, jetFade = 0.0f, albK = 1.0f, jetAlb = 0.0f;
        f32 shockR = 0.0f, shockStr = 0.0f;
    };

    static inline f32 aaa_smooth(f32 a, f32 b, f32 x) noexcept {
        const f32 t = std::clamp((x - a) / std::max(b - a, 1e-6f), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    static inline AaaExplosionCurves aaa_eval_curves(f32 t, int style, f32 scale) noexcept {
        AaaExplosionCurves c{};
        const f32 sc = std::clamp(scale, 0.35f, 5.0f);
        const f32 RMAX = 2.6f * sc;
        const f32 flash = std::exp(-t / 0.06f) + 0.35f * std::exp(-t / 0.25f);
        c.shockR = RMAX * (0.45f + 3.6f * (1.0f - std::exp(-t / 0.26f)));
        c.shockStr = std::exp(-t / 0.22f) * aaa_smooth(0.0f, 0.015f, t);

        if (style == 2) {
            // Buried charge / Landmine: no fireball, dense sunlit soil/dust core + towering radial dirt plumes!
            const f32 grow = 1.0f - std::exp(-t / 0.35f);
            c.R = RMAX * 0.95f * (0.05f + 0.95f * std::pow(grow, 0.8f)) * (1.0f + 0.035f * t);
            c.cy = c.R * 0.85f + 0.4f * sc * t;
            c.heat = -1.0f;
            c.cover = 1.0f;
            c.fade = 1.0f - aaa_smooth(5.5f, 9.9f, t);
            c.erode = 0.3f + 1.2f * aaa_smooth(2.5f, 9.5f, t);
            c.flash = 0.0f;
            c.Rd = 1.6f * RMAX * (1.0f - std::exp(-t / 0.5f)) + 0.3f * sc * t;
            c.dustH = (0.35f + 0.8f * (1.0f - std::exp(-t / 0.4f))) * sc;
            c.dustFade = aaa_smooth(0.02f, 0.3f, t) * (1.0f - 0.9f * aaa_smooth(5.0f, 9.8f, t));
            c.glow = 0.0f;
            c.jetFade = aaa_smooth(0.0f, 0.08f, t) * (1.0f - aaa_smooth(3.0f, 7.5f, t));
            c.jetLen = (c.jetFade > 0.0f)
                ? (8.5f * sc * (1.0f - std::exp(-t / 0.3f)) * (1.0f - 0.25f * aaa_smooth(1.5f, 5.0f, t)))
                : 0.0f;
            c.albK = 1.0f;
            c.jetAlb = 0.9f;
            return c;
        }
        if (style == 1) {
            // High-explosive ground burst / Air Raid / Artillery / C4: crisp fireball + dark soil ejecta spikes!
            const f32 grow = 1.0f - std::exp(-t / 0.9f);
            c.R = RMAX * 0.95f * (0.05f + 0.95f * std::pow(grow, 0.85f)) * (1.0f + 0.04f * t);
            c.cy = c.R * 0.72f + 0.32f * sc * std::max(t - 1.0f, 0.0f);
            c.heat = (t < 0.6f) ? 1.0f : std::exp(-(t - 0.6f) / 1.0f);
            c.cover = aaa_smooth(0.45f, 2.4f, t);
            c.fade = 1.0f - aaa_smooth(5.5f, 9.9f, t);
            c.erode = 0.35f + 1.1f * aaa_smooth(3.5f, 9.5f, t);
            c.flash = flash * 1.5f;
            c.Rd = 1.35f * RMAX * (1.0f - std::exp(-t / 0.45f)) + 0.2f * sc * t;
            c.dustH = (0.3f + 1.5f * (1.0f - std::exp(-t / 0.3f)) * std::exp(-t / 3.5f)) * sc;
            c.dustFade = aaa_smooth(0.02f, 0.3f, t) * (1.0f - 0.9f * aaa_smooth(5.0f, 9.8f, t));
            c.glow = c.heat * (1.0f - 0.65f * c.cover) * std::pow(grow, 0.7f);
            c.jetFade = aaa_smooth(0.02f, 0.12f, t) * (1.0f - aaa_smooth(0.9f, 2.4f, t));
            c.jetLen = (c.jetFade > 0.0f)
                ? (6.5f * sc * (1.0f - std::exp(-t / 0.22f)) * (1.0f - 0.4f * aaa_smooth(0.8f, 2.4f, t)))
                : 0.0f;
            c.albK = 0.3f + 0.7f * aaa_smooth(0.6f, 4.5f, t);
            c.jetAlb = 0.1f;
            return c;
        }
        // Classic Hollywood Fireball (Fuel Barrel / Thermobaric / Napalm / Grenade / Chemical / Plasma)
        const f32 grow = 1.0f - std::exp(-t / 1.5f);
        c.R = RMAX * (0.05f + 0.95f * std::pow(grow, 0.85f)) * (1.0f + 0.03f * t);
        c.cy = c.R * 0.72f + 0.2f * sc * std::max(t - 1.5f, 0.0f);
        c.heat = (t < 1.8f) ? 1.0f : std::exp(-(t - 1.8f) / 3.4f);
        c.cover = aaa_smooth(1.2f, 8.2f, t);
        c.fade = 1.0f - aaa_smooth(5.8f, 9.9f, t);
        c.erode = 0.35f + 1.1f * aaa_smooth(4.0f, 9.5f, t);
        c.flash = flash;
        c.Rd = 1.75f * RMAX * (1.0f - std::exp(-t / 0.6f)) + 0.22f * sc * t;
        c.dustH = (0.42f * grow + 0.02f * t) * sc;
        c.dustFade = aaa_smooth(0.04f, 0.6f, t) * (1.0f - 0.75f * aaa_smooth(6.5f, 10.0f, t));
        c.glow = c.heat * (1.0f - 0.65f * c.cover) * std::pow(grow, 0.7f);
        c.jetLen = 0.0f;
        c.jetFade = 0.0f;
        c.albK = 1.0f;
        c.jetAlb = 0.0f;
        return c;
    }

    static constexpr u32 kMaxAaaExplosions = 6u;
    static constexpr u32 kMaxLiveFires = 8u;
    static constexpr u32 kAaaSparkCount = 300u;
    static constexpr u32 kAaaEmberCount = 120u;
    static constexpr u32 kAaaDebrisCount = 60u;
    static constexpr u32 kAaaParticlesPerBlast = kAaaSparkCount + kAaaEmberCount + kAaaDebrisCount; // 480
    static constexpr f32 kAaaSimDt = 1.0f / 120.0f;
    static constexpr f32 kAaaDuration = 10.0f;

    struct AaaParticleItem {
        u8  kind = 0u; // 0=spark, 1=ember, 2=debris
        f32 t0 = 0.0f;
        f32 life = 1.0f;
        f32 size = 0.02f;
        f32 drag = 1.0f;
        f32 grav = 9.8f;
        f32 rnd = 0.5f;
        Vec3 init_pos{0.0f, 0.0f, 0.0f};
        Vec3 init_vel{0.0f, 0.0f, 0.0f};
        Vec3 pos{0.0f, 0.0f, 0.0f};
        Vec3 vel{0.0f, 0.0f, 0.0f};
    };

    struct ActiveAaaExplosion {
        Vec3 ground_pos{0.0f, 0.0f, 0.0f};
        f32 age = 0.0f;
        f32 sim_t = 0.0f;
        f32 duration = kAaaDuration;
        f32 scale = 1.0f;
        int style = 0; // 0=Fireball, 1=HE Air Raid, 2=Buried Dirt Geyser
        bool tower = false; // cinematic compound plume
        u8  palette = 0u;
        f32 seed = 1.0f;
        std::vector<AaaParticleItem> particles;
    };

    struct LiveFireSource {
        Vec3 position{0.0f, 0.0f, 0.0f};
        f32 radius = 0.65f;
        f32 height = 1.85f;
        f32 intensity = 1.40f;
        f32 smoke_ratio = 0.60f;
        i32 palette = 0; // 0..4
        int fire_preset = 0; // 0=Campfire, 1=Oil Pool, 2=Torch, 3=Burning Wreck, 4=Gas Jet, 5=Chemical
        f32 seed = 1.0f;
        f32 flicker_speed = 1.0f;
        f32 wind_bend = 1.0f;
        f32 soot_darkness = 0.72f;
        f32 age = 0.0f;
        f32 remaining_sec = -1.0f; // < 0 permanent, > 0 lingering post-explosion fire
        f32 cook_timer = 0.0f;
    };

    struct PyroParticle {
        Vec3 pos{0.0f, 0.0f, 0.0f};
        Vec3 vel{0.0f, 0.0f, 0.0f};
        f32 s0 = 1.0f, s1 = 3.0f;
        f32 age = 0.0f, life = 1.0f;
        f32 seed = 0.5f, ex = 1.0f;
        f32 drag = 1.0f, buoy = 2.0f;
        u8  type = 0u; // 0=fire, 1=smoke, 2=dust, 3=spark, 4=flash
        bool alive = false;
    };

    struct PyroScheduledEvent {
        f32 delay = 0.0f;
        Vec3 pos{0.0f, 0.0f, 0.0f};
        f32 scale = 1.0f;
        u8  kind = 0u; // 0=fire_lobe, 1=fire_stem, 2=pyro_smoke_tier, 3=dust_wave
        int index = 0;
        int style = 0;
    };

    struct PyroSmokeTrailer {
        Vec3 pos{0.0f, 0.0f, 0.0f};
        Vec3 vel{0.0f, 0.0f, 0.0f};
        f32 t = 0.0f, life = 2.0f, acc = 0.0f, scale = 1.0f;
        bool low = false;
    };

    struct ExplosionStudioState {
        int active_preset = 2; // Default: Fuel Barrel / Car
        int active_fire_preset = 0; // Default: Campfire
        int aaa_style = 0; // 0=Fireball, 1=HE Air Raid, 2=Dirt Geyser
        int engine_mode = 0; // 0=Pyro Fireball (0.15ms Full-Res!), 1=AAA 128^3 Vol, 2=3D Fluid Grid

        // Physics & Fluid Solver Controls
        f32 tnt_kg = 12.0f;
        f32 blast_radius = 6.8f;
        f32 buoyancy = 2.6f;
        f32 vorticity = 0.36f;
        f32 cooling = 1.05f;
        f32 smoke_yield = 0.88f;
        f32 smoke_decay = 0.14f;
        f32 peak_temp = 1.35f;
        f32 blast_speed = 11.5f;
        int grid_quality = 1; // 0 = 64^3 Fast, 1 = 96^3 Pro, 2 = 128^3 Cinema
        physics::ExplosionPreset sim_preset = physics::ExplosionPreset::GroundImpact;

        // Hollywood 3D Volumetric Look & Fire Chemistry Controls
        renderer::WorldRenderer::ExplosionLookSettings look{};

        // World Side-Effects & Director Controls
        bool click_to_detonate = false;
        bool click_to_ignite = false;
        bool couple_wind = true;
        bool enable_physics_impulse = true;
        bool enable_rt_flash = true;
        bool enable_sound_delay = true;
        bool enable_water_ripples = true;
        bool enable_chain_reactions = true;
        bool auto_lingering_fire = true;
        bool cinematic_plume = true; // compound flame-neck + towering smoke crown (large blasts)
        f32 camera_shake_mult = 1.0f;
        f32 chromatic_shock_gain = 0.65f;
        f32 time_scale = 1.0f; // 0.05x .. 1.0x cinematic slow-mo!

        // Director Timeline Scrubber (matching explosion_aaa reference!)
        bool timeline_paused = false;
        bool timeline_loop = false;
        f32 timeline_scrub_t = 0.0f;

        // Continuous Fire spawn parameters
        f32 fire_radius = 0.65f;
        f32 fire_height = 1.85f;
        f32 fire_intensity = 1.45f;
        f32 fire_smoke = 0.55f;
        f32 fire_flicker = 1.05f;
        f32 fire_wind_bend = 1.00f;
        i32 fire_palette = 0;

        // Live runtime state
        f32 chromatic_shock = 0.0f;
        f32 volume_active_timer = 0.0f;
        u64 detonate_counter = 1u;
        u64 fire_counter = 1u;
        u32 last_gpu_particle_count = 0u;
        u32 last_pyro_sprite_count = 0u;
        u32 pyro_rng = 0xCAFEBABEu;
        u32 pyro_cursor = 0u;
        f32 pyro_fire_light = 0.0f;
        Vec3 pyro_light_pos{0.0f, 1.5f, 0.0f};
        f32 pyro_fire_emit_acc = 0.0f;
        bool initialized = false;
        std::vector<PyroParticle> pyro_pool;
        std::vector<PyroScheduledEvent> pyro_events;
        std::vector<PyroSmokeTrailer> pyro_trailers;
        std::vector<ActiveAaaExplosion> aaa_blasts;
        std::vector<LiveFireSource> live_fires;
        struct PendingChainBlast {
            int entity_idx = -1;
            f32 delay = 0.0f;
        };
        std::vector<PendingChainBlast> chain_queue;
    };
    ExplosionStudioState exp_studio_{};

    static inline void aaa_init_particles(ActiveAaaExplosion& blast, u32 seed_u) {
        blast.particles.resize(kAaaParticlesPerBlast);
        u32 s = seed_u * 7919u + 13u;
        auto rnd = [&]() -> f32 {
            s += 0x6D2B79F5u;
            u32 t = (s ^ (s >> 15u)) * (1u | s);
            t = (t + ((t ^ (t >> 7u)) * (61u | t))) ^ t;
            return static_cast<f32>(t ^ (t >> 14u)) * (1.0f / 4294967296.0f);
        };
        auto dir_up = [&](f32 min_y) -> Vec3 {
            const f32 y = min_y + (1.0f - min_y) * rnd();
            const f32 a = rnd() * 6.2831853f;
            const f32 r = std::sqrt(std::max(0.0f, 1.0f - y * y));
            return {r * std::cos(a), y, r * std::sin(a)};
        };
        const f32 sc = std::clamp(blast.scale, 0.45f, 3.5f);
        const f32 vel_sc = std::sqrt(sc);
        for (u32 i = 0u; i < kAaaParticlesPerBlast; ++i) {
            auto& p = blast.particles[i];
            const u8 ty = (i < kAaaSparkCount) ? 0u : ((i < kAaaSparkCount + kAaaEmberCount) ? 1u : 2u);
            p.kind = ty;
            p.rnd = rnd();
            if (blast.style == 2) {
                // Buried Dirt Geyser: clods & flying soil chunks
                const bool big = (ty == 2u);
                const Vec3 d = dir_up(0.08f);
                const f32 sp = ((big ? 5.0f : 7.0f) + (big ? 9.0f : 15.0f) * std::pow(rnd(), 1.4f)) * vel_sc;
                p.kind = 2u;
                p.t0 = 0.2f * rnd();
                p.life = kAaaDuration;
                p.size = (big ? (0.05f + 0.16f * std::pow(rnd(), 3.0f)) : (0.014f + 0.036f * rnd())) * sc;
                p.drag = big ? 0.2f : 0.6f;
                p.grav = 9.8f;
                p.init_pos = {d.x * 0.4f * sc, (0.2f + d.y * 0.4f) * sc, d.z * 0.4f * sc};
                p.init_vel = d * sp;
            } else if (ty == 0u) {
                // High-velocity incandescent sparks
                const Vec3 d = dir_up(0.05f);
                const f32 sp = (4.0f + 17.0f * std::pow(rnd(), 1.8f)) * vel_sc;
                p.t0 = (blast.style == 1 ? 0.6f : 1.3f) * std::pow(rnd(), 2.2f);
                p.life = 0.5f + 1.9f * rnd();
                p.size = (0.010f + 0.015f * rnd()) * std::clamp(sc, 0.7f, 2.2f);
                p.drag = 1.3f + rnd();
                p.grav = 7.0f;
                p.init_pos = {d.x * 0.25f * sc, (0.3f + d.y * 0.25f) * sc, d.z * 0.25f * sc};
                p.init_vel = d * sp;
            } else if (ty == 1u) {
                // Rising glowing embers curling out of the fireball
                const f32 t0 = 0.4f + 3.6f * rnd();
                const auto cv = aaa_eval_curves(t0, blast.style, blast.scale);
                const f32 a = rnd() * 6.2831853f;
                const f32 y = rnd() * 2.0f - 1.0f;
                const f32 sr = std::sqrt(std::max(0.0f, 1.0f - y * y));
                const f32 rad = cv.R * 0.85f * std::cbrt(rnd());
                const Vec3 d{sr * std::cos(a), y, sr * std::sin(a)};
                const f32 sp = (0.4f + 1.8f * rnd()) * vel_sc;
                p.t0 = t0;
                p.life = 1.5f + 2.8f * rnd();
                p.size = ((blast.style == 1 ? 0.022f : 0.014f) + 0.014f * rnd()) * std::clamp(sc, 0.7f, 2.2f);
                p.drag = 0.7f;
                p.grav = 0.9f;
                p.init_pos = {d.x * rad, std::max(0.05f, cv.cy + d.y * rad), d.z * rad};
                p.init_vel = {d.x * sp, d.y * sp + (0.8f + 1.6f * rnd()) * vel_sc, d.z * sp};
                if (blast.tower) {
                    // Bright vertical embers climb through the WHOLE black smoke column (0.5s..7.5s)!
                    const f32 col_h = 0.3f + rnd() * cv.R * 4.2f;
                    const f32 col_r = cv.R * (0.20f + 0.65f * std::sqrt(rnd()));
                    p.t0 = 0.15f + 2.8f * rnd();
                    p.init_pos = {std::cos(a) * col_r, col_h, std::sin(a) * col_r};
                    p.init_vel = {d.x * sp * 0.45f, (1.8f + 2.6f * rnd()) * vel_sc, d.z * sp * 0.45f};
                    p.life = 3.2f + 3.8f * rnd();
                    p.size = (0.018f + 0.018f * rnd()) * std::clamp(sc, 0.7f, 2.2f);
                }
            } else {
                // Tumbling dark polygonal debris / shrapnel shards
                const bool raid = (blast.style == 1);
                const Vec3 d = dir_up(raid ? 0.35f : 0.20f);
                const f32 sp = (raid ? (6.0f + 13.0f * rnd()) : (4.0f + 10.0f * rnd())) * vel_sc;
                p.t0 = 0.3f * rnd();
                p.life = kAaaDuration;
                p.size = ((raid ? 0.05f : 0.035f) + (raid ? 0.14f : 0.09f) * std::pow(rnd(), 2.0f)) * std::clamp(sc, 0.7f, 2.4f)
                         * (blast.tower ? 1.35f : 1.0f);
                p.drag = 0.25f;
                p.grav = 9.8f;
                p.init_pos = {d.x * 0.3f * sc, (0.2f + d.y * 0.3f) * sc, d.z * 0.3f * sc};
                p.init_vel = d * sp;
            }
            p.pos = p.init_pos;
            p.vel = p.init_vel;
        }
        blast.sim_t = 0.0f;
    }

    static inline void aaa_reset_sim(ActiveAaaExplosion& blast) noexcept {
        for (auto& p : blast.particles) {
            p.pos = p.init_pos;
            p.vel = p.init_vel;
        }
        blast.sim_t = 0.0f;
    }

    void aaa_sim_to(ActiveAaaExplosion& blast, f32 target_t, const Vec3& wind_vel) noexcept {
        if (target_t < blast.sim_t) aaa_reset_sim(blast);
        int safety = 0;
        while (blast.sim_t + kAaaSimDt <= target_t && safety < 1400) {
            const f32 simT = blast.sim_t;
            for (auto& p : blast.particles) {
                const f32 age = simT - p.t0;
                if (age < 0.0f || age > p.life) continue;
                f32 wx = wind_vel.x * (p.kind == 1u ? 0.35f : 0.06f);
                f32 wz = wind_vel.z * (p.kind == 1u ? 0.35f : 0.06f);
                if (p.kind == 1u) {
                    wx += std::sin(age * 2.3f + p.rnd * 40.0f) * 1.2f;
                    wz += std::cos(age * 1.9f + p.rnd * 70.0f) * 1.2f;
                }
                p.vel.x += (wx - p.drag * p.vel.x) * kAaaSimDt;
                p.vel.y += (-p.grav - p.drag * p.vel.y) * kAaaSimDt;
                p.vel.z += (wz - p.drag * p.vel.z) * kAaaSimDt;
                p.pos = p.pos + p.vel * kAaaSimDt;
                // Bounce against real terrain ground height (relative to blast.ground_pos.y)
                const f32 local_gy = has_terrain_ground()
                    ? (ground_height_at(blast.ground_pos.x + p.pos.x, blast.ground_pos.z + p.pos.z) - blast.ground_pos.y)
                    : 0.0f;
                if (p.pos.y < local_gy) {
                    p.pos.y = local_gy;
                    const f32 rest = (p.kind == 2u) ? 0.28f : 0.40f;
                    const f32 fr   = (p.kind == 2u) ? 0.55f : 0.70f;
                    p.vel.y *= -rest;
                    p.vel.x *= fr;
                    p.vel.z *= fr;
                    if (std::abs(p.vel.y) < 0.25f) p.vel.y = 0.0f;
                }
            }
            blast.sim_t += kAaaSimDt;
            ++safety;
        }
    }

    static inline Vec3 aaa_palette_spark_color(f32 intensity, f32 heat_k, u8 pal) noexcept {
        if (pal == 3u) return {intensity * (0.14f + 0.35f * heat_k), intensity * 1.05f, intensity * (0.08f + 0.25f * heat_k)};
        if (pal == 4u) return {intensity * (0.30f + 0.55f * heat_k), intensity * (0.65f + 0.35f * heat_k), intensity * 1.35f};
        if (pal == 1u) return {intensity * 1.05f, intensity * (0.45f + 0.50f * heat_k), intensity * (0.18f + 0.55f * heat_k * heat_k)};
        if (pal == 2u) return {intensity * 1.10f, intensity * (0.16f + 0.48f * heat_k), intensity * (0.02f + 0.22f * heat_k * heat_k)};
        return {intensity, intensity * (0.22f + 0.60f * heat_k), intensity * (0.03f + 0.42f * heat_k * heat_k)};
    }

    void apply_fire_preset(int preset_id) noexcept {
        auto& es = exp_studio_;
        es.active_fire_preset = std::clamp(preset_id, 0, 5);
        switch (es.active_fire_preset) {
        case 0: // Campfire
            es.fire_radius = 0.55f; es.fire_height = 1.65f; es.fire_intensity = 1.38f;
            es.fire_smoke = 0.45f; es.fire_flicker = 1.05f; es.fire_wind_bend = 0.90f; es.fire_palette = 0;
            break;
        case 1: // Oil Pool Fire (wide, intense, thick black oily smoke)
            es.fire_radius = 1.45f; es.fire_height = 2.65f; es.fire_intensity = 1.65f;
            es.fire_smoke = 1.15f; es.fire_flicker = 0.95f; es.fire_wind_bend = 1.15f; es.fire_palette = 2;
            break;
        case 2: // Torch / Brazier
            es.fire_radius = 0.28f; es.fire_height = 1.05f; es.fire_intensity = 1.45f;
            es.fire_smoke = 0.30f; es.fire_flicker = 1.35f; es.fire_wind_bend = 0.85f; es.fire_palette = 0;
            break;
        case 3: // Burning Wreck / Building Fire
            es.fire_radius = 1.80f; es.fire_height = 3.60f; es.fire_intensity = 1.55f;
            es.fire_smoke = 1.35f; es.fire_flicker = 0.90f; es.fire_wind_bend = 1.25f; es.fire_palette = 2;
            break;
        case 4: // High-Pressure Gas Jet
            es.fire_radius = 0.42f; es.fire_height = 3.50f; es.fire_intensity = 2.15f;
            es.fire_smoke = 0.14f; es.fire_flicker = 1.85f; es.fire_wind_bend = 0.55f; es.fire_palette = 1;
            break;
        case 5: // Chemical / Plasma Blaze
            es.fire_radius = 0.95f; es.fire_height = 2.40f; es.fire_intensity = 1.75f;
            es.fire_smoke = 0.72f; es.fire_flicker = 1.25f; es.fire_wind_bend = 1.05f; es.fire_palette = 3;
            break;
        }
    }

    void spawn_volumetric_fire(const Vec3& pos, f32 radius = -1.0f, f32 height = -1.0f,
                               int preset_override = -1, f32 duration_sec = -1.0f) {
        auto& es = exp_studio_;
        if (!es.initialized) apply_explosion_preset(es.active_preset);
        const int saved_fp = es.active_fire_preset;
        if (preset_override >= 0 && preset_override <= 5) apply_fire_preset(preset_override);

        LiveFireSource f{};
        f.position = pos;
        f.radius = (radius > 0.0f) ? radius : es.fire_radius;
        f.height = (height > 0.0f) ? height : es.fire_height;
        f.intensity = es.fire_intensity;
        f.smoke_ratio = es.fire_smoke;
        f.palette = es.fire_palette;
        f.fire_preset = es.active_fire_preset;
        f.seed = static_cast<f32>(es.fire_counter++) * 1.73f + 0.37f;
        f.flicker_speed = es.fire_flicker;
        f.wind_bend = es.fire_wind_bend;
        f.soot_darkness = (es.active_fire_preset == 1 || es.active_fire_preset == 3) ? 0.90f : 0.72f;
        f.age = 0.0f;
        f.remaining_sec = duration_sec;

        if (es.live_fires.size() >= kMaxLiveFires) {
            es.live_fires.erase(es.live_fires.begin());
        }
        es.live_fires.push_back(f);

        if (preset_override >= 0 && preset_override <= 5 && saved_fp != preset_override) {
            apply_fire_preset(saved_fp);
        }
    }

    void extinguish_fires_near(const Vec3& pos, f32 radius) noexcept {
        auto& fs = exp_studio_.live_fires;
        if (radius <= 0.0f) {
            fs.clear();
            return;
        }
        for (usize i = 0; i < fs.size();) {
            if (math::length(fs[i].position - pos) <= radius) {
                fs.erase(fs.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }

    void spawn_aaa_explosion_instance(const Vec3& pos, f32 rad, int style_override = -1, u8 palette_override = 255u) {
        auto& es = exp_studio_;
        ActiveAaaExplosion b{};
        const f32 gy = has_terrain_ground() ? ground_height_at(pos.x, pos.z) : destructible_ground_y_;
        b.ground_pos = {pos.x, (std::abs(pos.y - gy) < 1.5f) ? gy : pos.y, pos.z};
        b.age = 0.0f;
        b.duration = kAaaDuration;
        b.scale = std::clamp(rad / 5.5f, 0.45f, 4.2f);
        b.style = (style_override >= 0 && style_override <= 2) ? style_override : es.aaa_style;
        b.palette = (palette_override <= 4u) ? palette_override : es.look.fire_palette;
        b.tower = es.cinematic_plume && b.style != 2 && b.scale >= 0.9f;
        const u32 seed_u = static_cast<u32>((es.detonate_counter * 1664525u + 1013904223u) & 0xFFFFu) + 1u;
        b.seed = static_cast<f32>(seed_u % 997u) * 0.137f + 1.0f;
        aaa_init_particles(b, seed_u);

        if (es.aaa_blasts.size() >= kMaxAaaExplosions) {
            es.aaa_blasts.erase(es.aaa_blasts.begin());
        }
        es.aaa_blasts.push_back(std::move(b));
        es.timeline_scrub_t = 0.0f;
    }

    void apply_explosion_preset(int preset_id) noexcept {
        auto& es = exp_studio_;
        es.active_preset = std::clamp(preset_id, 0, 7);
        es.initialized = true;
        switch (es.active_preset) {
        case 0: // Frag Grenade
            es.tnt_kg = 0.6f; es.blast_radius = 3.2f; es.buoyancy = 2.1f; es.vorticity = 0.28f;
            es.cooling = 1.55f; es.smoke_yield = 0.62f; es.smoke_decay = 0.22f; es.peak_temp = 1.15f; es.blast_speed = 9.0f;
            es.sim_preset = physics::ExplosionPreset::HighExplosive;
            es.aaa_style = 1; // crisp HE burst + dark sparks
            es.look.fire_palette = 1u; es.look.fire_intensity = 1.35f; es.look.subvoxel_detail = 0.72f;
            es.look.extinction = 1.45f; es.look.smoke_brightness = 0.92f; es.look.soot_darkness = 0.55f;
            es.look.internal_glow = 1.15f; es.look.shock_strength = 0.80f; es.look.thermal_expansion = 0.95f;
            es.look.soot_cover_mult = 0.90f; es.look.dust_skirt_mult = 0.85f; es.look.ejecta_jet_mult = 0.85f;
            es.look.flash_core_mult = 1.15f; es.look.crinkle_detail = 0.95f;
            break;
        case 1: // C4 Breach Charge
            es.tnt_kg = 3.5f; es.blast_radius = 5.0f; es.buoyancy = 2.4f; es.vorticity = 0.34f;
            es.cooling = 1.35f; es.smoke_yield = 0.72f; es.smoke_decay = 0.18f; es.peak_temp = 1.45f; es.blast_speed = 13.5f;
            es.sim_preset = physics::ExplosionPreset::HighExplosive;
            es.aaa_style = 1; // HE burst
            es.look.fire_palette = 1u; es.look.fire_intensity = 1.65f; es.look.subvoxel_detail = 0.76f;
            es.look.extinction = 1.65f; es.look.smoke_brightness = 0.88f; es.look.soot_darkness = 0.68f;
            es.look.internal_glow = 1.35f; es.look.shock_strength = 1.20f; es.look.thermal_expansion = 1.35f;
            es.look.soot_cover_mult = 0.95f; es.look.dust_skirt_mult = 1.00f; es.look.ejecta_jet_mult = 1.10f;
            es.look.flash_core_mult = 1.45f; es.look.crinkle_detail = 1.05f;
            break;
        case 2: // Fuel Barrel / Car Tank (rich rolling Hollywood cauliflower fireball + heavy dark oily soot!)
            es.tnt_kg = 12.0f; es.blast_radius = 6.8f; es.buoyancy = 2.8f; es.vorticity = 0.42f;
            es.cooling = 0.92f; es.smoke_yield = 0.95f; es.smoke_decay = 0.13f; es.peak_temp = 1.45f; es.blast_speed = 11.5f;
            es.sim_preset = physics::ExplosionPreset::GroundImpact;
            es.aaa_style = 0; // Hollywood Fireball
            es.look.fire_palette = 2u; es.look.fire_intensity = 1.45f; es.look.subvoxel_detail = 0.80f;
            es.look.extinction = 1.95f; es.look.smoke_brightness = 0.95f; es.look.soot_darkness = 0.86f;
            es.look.internal_glow = 1.55f; es.look.shock_strength = 0.90f; es.look.thermal_expansion = 1.25f;
            es.look.soot_cover_mult = 1.05f; es.look.dust_skirt_mult = 1.10f; es.look.ejecta_jet_mult = 0.65f;
            es.look.flash_core_mult = 1.05f; es.look.crinkle_detail = 1.10f;
            break;
        case 3: // Artillery 155mm Shell (HE Ground Burst + Tall Radial Dirt Ejecta Spikes!)
            es.tnt_kg = 45.0f; es.blast_radius = 9.5f; es.buoyancy = 3.2f; es.vorticity = 0.46f;
            es.cooling = 0.98f; es.smoke_yield = 1.05f; es.smoke_decay = 0.12f; es.peak_temp = 1.60f; es.blast_speed = 16.5f;
            es.sim_preset = physics::ExplosionPreset::GroundImpact;
            es.aaa_style = 1; // HE Air Raid / Artillery Ground Burst
            es.look.fire_palette = 0u; es.look.fire_intensity = 1.60f; es.look.subvoxel_detail = 0.82f;
            es.look.extinction = 2.05f; es.look.smoke_brightness = 1.00f; es.look.soot_darkness = 0.76f;
            es.look.internal_glow = 1.45f; es.look.shock_strength = 1.35f; es.look.thermal_expansion = 1.50f;
            es.look.soot_cover_mult = 1.00f; es.look.dust_skirt_mult = 1.25f; es.look.ejecta_jet_mult = 1.30f;
            es.look.flash_core_mult = 1.30f; es.look.crinkle_detail = 1.12f;
            break;
        case 4: // Thermobaric (Massive Fuel-Air Fireball + Giant Mach-Stem Dust Skirt!)
            es.tnt_kg = 90.0f; es.blast_radius = 12.5f; es.buoyancy = 3.8f; es.vorticity = 0.54f;
            es.cooling = 0.78f; es.smoke_yield = 1.15f; es.smoke_decay = 0.10f; es.peak_temp = 1.85f; es.blast_speed = 20.0f;
            es.sim_preset = physics::ExplosionPreset::GroundImpact;
            es.aaa_style = 0; // Giant Fireball
            es.look.fire_palette = 0u; es.look.fire_intensity = 1.85f; es.look.subvoxel_detail = 0.85f;
            es.look.extinction = 2.20f; es.look.smoke_brightness = 1.05f; es.look.soot_darkness = 0.82f;
            es.look.internal_glow = 1.80f; es.look.shock_strength = 1.65f; es.look.thermal_expansion = 2.10f;
            es.look.soot_cover_mult = 0.92f; es.look.dust_skirt_mult = 1.45f; es.look.ejecta_jet_mult = 0.90f;
            es.look.flash_core_mult = 1.50f; es.look.crinkle_detail = 1.18f;
            break;
        case 5: // Buried Landmine (Sunlit Dirt & Soil Geyser Plume — NO Fireball, Giant Billowing Ejecta!)
            es.tnt_kg = 8.0f; es.blast_radius = 6.2f; es.buoyancy = 2.9f; es.vorticity = 0.38f;
            es.cooling = 1.25f; es.smoke_yield = 1.10f; es.smoke_decay = 0.15f; es.peak_temp = 1.15f; es.blast_speed = 13.0f;
            es.sim_preset = physics::ExplosionPreset::BuriedCharge;
            es.aaa_style = 2; // Buried Dirt Geyser!
            es.look.fire_palette = 0u; es.look.fire_intensity = 1.00f; es.look.subvoxel_detail = 0.86f;
            es.look.extinction = 2.30f; es.look.smoke_brightness = 1.05f; es.look.soot_darkness = 0.45f;
            es.look.internal_glow = 0.60f; es.look.shock_strength = 0.95f; es.look.thermal_expansion = 1.05f;
            es.look.soot_cover_mult = 1.00f; es.look.dust_skirt_mult = 1.35f; es.look.ejecta_jet_mult = 1.40f;
            es.look.flash_core_mult = 0.30f; es.look.crinkle_detail = 1.15f;
            break;
        case 6: // Chemical / Wildfire Green
            es.tnt_kg = 20.0f; es.blast_radius = 8.0f; es.buoyancy = 2.5f; es.vorticity = 0.44f;
            es.cooling = 0.82f; es.smoke_yield = 1.05f; es.smoke_decay = 0.11f; es.peak_temp = 1.55f; es.blast_speed = 12.0f;
            es.sim_preset = physics::ExplosionPreset::GroundImpact;
            es.aaa_style = 0;
            es.look.fire_palette = 3u; es.look.fire_intensity = 1.55f; es.look.subvoxel_detail = 0.80f;
            es.look.extinction = 1.85f; es.look.smoke_brightness = 0.95f; es.look.soot_darkness = 0.74f;
            es.look.internal_glow = 1.65f; es.look.shock_strength = 1.05f; es.look.thermal_expansion = 1.35f;
            es.look.soot_cover_mult = 0.95f; es.look.dust_skirt_mult = 1.05f; es.look.ejecta_jet_mult = 0.75f;
            es.look.flash_core_mult = 1.10f; es.look.crinkle_detail = 1.05f;
            break;
        case 7: // Sci-Fi Plasma / EMP
            es.tnt_kg = 35.0f; es.blast_radius = 9.0f; es.buoyancy = 1.9f; es.vorticity = 0.50f;
            es.cooling = 1.15f; es.smoke_yield = 0.65f; es.smoke_decay = 0.20f; es.peak_temp = 1.90f; es.blast_speed = 18.0f;
            es.sim_preset = physics::ExplosionPreset::HighExplosive;
            es.aaa_style = 0;
            es.look.fire_palette = 4u; es.look.fire_intensity = 2.00f; es.look.subvoxel_detail = 0.72f;
            es.look.extinction = 1.35f; es.look.smoke_brightness = 1.15f; es.look.soot_darkness = 0.45f;
            es.look.internal_glow = 1.95f; es.look.shock_strength = 1.85f; es.look.thermal_expansion = 1.85f;
            es.look.soot_cover_mult = 0.65f; es.look.dust_skirt_mult = 0.90f; es.look.ejecta_jet_mult = 0.60f;
            es.look.flash_core_mult = 1.75f; es.look.crinkle_detail = 0.92f;
            break;
        }
    }

    void sync_explosion_sim_config(const Vec3& focus_center, bool allow_recenter) {
        if (!exp_studio_.initialized) apply_explosion_preset(exp_studio_.active_preset);
        auto& es = exp_studio_;
        physics::ExplosionConfig cfg = explosion_sys_.config();
        const physics::ExplosionQuality want_q =
            (es.grid_quality == 0) ? physics::ExplosionQuality::Low
          : (es.grid_quality == 2) ? physics::ExplosionQuality::High
                                   : physics::ExplosionQuality::Medium;
        const bool quality_changed = (cfg.quality != want_q);
        const f32 gy = has_terrain_ground() ? ground_height_at(focus_center.x, focus_center.z) : destructible_ground_y_;
        const f32 span_xz = std::clamp(es.blast_radius * 5.2f, 22.0f, 64.0f);
        const f32 span_y  = std::clamp(es.blast_radius * 4.4f, 18.0f, 52.0f);

        const Vec3 dmin = cfg.domain.origin;
        const Vec3 dmax = cfg.domain.origin + cfg.domain.extent;
        const bool out_of_box = (focus_center.x < dmin.x + 3.0f || focus_center.x > dmax.x - 3.0f ||
                                 focus_center.z < dmin.z + 3.0f || focus_center.z > dmax.z - 3.0f ||
                                 focus_center.y < dmin.y + 0.5f || focus_center.y > dmax.y - 4.0f);
        const bool idle_or_empty = (es.volume_active_timer <= 0.01f);

        cfg.quality = want_q;
        cfg.world_buoyancy = es.buoyancy;
        cfg.vorticity = es.vorticity;
        cfg.temperature_cooling = es.cooling;
        cfg.smoke_yield = es.smoke_yield;
        cfg.smoke_dissipation = es.smoke_decay;
        cfg.peak_temperature = es.peak_temp;
        cfg.explosion_radius = es.blast_radius;
        cfg.blast_speed = es.blast_speed;
        cfg.sound_speed = es.enable_sound_delay ? 343.0f : 100000.0f;
        cfg.burst_duration = std::clamp(6.5f + es.blast_radius * 0.45f, 6.0f, 14.0f);

        if (quality_changed || (allow_recenter && (idle_or_empty || out_of_box))) {
            cfg.domain.origin = {focus_center.x - span_xz * 0.5f, gy - 1.2f, focus_center.z - span_xz * 0.5f};
            cfg.domain.extent = {span_xz, span_y, span_xz};
            cfg.domain.ground_y = gy;
            explosion_sys_.configure(cfg);
            if (fracture_bridge_) explosion_sys_.attach_destructibles(&fracture_sys_);
        } else {
            explosion_sys_.set_ground_y(gy);
        }
    }

    static constexpr u32 kPyroMaxParticles = 4096u;

    f32 pyro_rand01() noexcept {
        u32& s = exp_studio_.pyro_rng;
        s += 0x6D2B79F5u;
        u32 t = (s ^ (s >> 15u)) * (1u | s);
        t = (t + ((t ^ (t >> 7u)) * (61u | t))) ^ t;
        return static_cast<f32>(t ^ (t >> 14u)) * (1.0f / 4294967296.0f);
    }
    f32 pyro_rr(f32 a, f32 b) noexcept { return a + (b - a) * pyro_rand01(); }

    void emit_pyro_p(u8 type, const Vec3& pos, const Vec3& vel,
                     f32 s0, f32 s1, f32 life, f32 ex, f32 drag, f32 buoy) {
        auto& es = exp_studio_;
        if (es.pyro_pool.size() < kPyroMaxParticles) es.pyro_pool.resize(kPyroMaxParticles);
        u32 i = es.pyro_cursor;
        for (u32 k = 0; k < 64u && es.pyro_pool[i].alive; ++k) i = (i + 1u) % kPyroMaxParticles;
        es.pyro_cursor = (i + 1u) % kPyroMaxParticles;
        auto& p = es.pyro_pool[i];
        p.pos = pos;
        p.vel = vel;
        p.s0 = std::max(0.05f, s0);
        p.s1 = std::max(0.05f, s1);
        p.age = 0.0f;
        p.life = std::max(0.04f, life);
        p.seed = pyro_rand01();
        p.type = type;
        p.ex = ex;
        p.drag = drag;
        p.buoy = buoy;
        p.alive = true;
    }

    // Hybrid Auxiliary Pyro Layers (ONLY the photorealistic layers: Flash Core + Supersonic Ground Dust Ring +
    // 150 Velocity-Stretched Sparks + 9-12 Ballistic Arcing Smoke Streamers — ZERO soap-bubble fireball billboards!)
    void spawn_pyro_explosion(const Vec3& pos, f32 blast_rad, int style) {
        auto& es = exp_studio_;
        const f32 gy = has_terrain_ground() ? ground_height_at(pos.x, pos.z) : destructible_ground_y_;
        const Vec3 pt{pos.x, (std::abs(pos.y - gy) < 1.8f) ? gy : pos.y, pos.z};
        const f32 sc = std::clamp(blast_rad / 9.5f, 0.35f, 2.5f);

        es.pyro_fire_light = std::max(es.pyro_fire_light, (style == 2) ? 0.15f : 1.35f);
        es.pyro_light_pos = pt + Vec3{0.0f, std::max(1.5f, 2.4f * sc), 0.0f};

        // Layer 1: Incandescent Flash Core Glow (blinding detonation core for 0..0.4s!)
        if (style != 2) {
            emit_pyro_p(4u, pt + Vec3{0.0f, 0.9f * sc, 0.0f}, {0, 0, 0}, 8.5f * sc, 10.5f * sc, 0.24f, 1.55f, 0.0f, 0.0f);
            emit_pyro_p(4u, pt + Vec3{0.0f, 1.8f * sc, 0.0f}, {0, 0, 0}, 4.8f * sc,  6.0f * sc, 0.45f, 1.45f, 0.0f, 0.0f);
        }

        // Layer 2: Supersonic Rolling Ground Shockwave Dust Ring (44 radial floor puffs + 4 secondary rolling waves!)
        const int ring_n = (style == 2) ? 54 : 44;
        for (int i = 0; i < ring_n; ++i) {
            const f32 a = (static_cast<f32>(i) / static_cast<f32>(ring_n)) * 6.2831853f + pyro_rr(-0.1f, 0.1f);
            const f32 s = pyro_rr(18.0f, 34.0f) * sc;
            emit_pyro_p(2u,
                        {pt.x + std::cos(a) * 1.8f * sc, pt.y + 0.35f * sc, pt.z + std::sin(a) * 1.8f * sc},
                        {std::cos(a) * s, pyro_rr(0.5f, 2.4f) * sc, std::sin(a) * s},
                        1.8f * sc, pyro_rr(5.5f, 9.5f) * sc, pyro_rr(1.3f, 2.2f), pyro_rr(0.70f, 1.0f), 2.3f, 0.25f);
        }
        for (int k = 0; k < 4; ++k) {
            es.pyro_events.push_back({static_cast<f32>(k) * 0.10f, pt, sc, 3u, k, style});
        }

        // Layer 3: 150 Crisp Full-Res Velocity-Stretched Glowing Sparks/Embers
        if (style != 2) {
            for (int i = 0; i < 150; ++i) {
                const f32 a = pyro_rr(0.0f, 6.2831853f);
                const f32 e = pyro_rr(0.16f, 1.42f);
                const f32 sp = pyro_rr(12.0f, 44.0f) * std::sqrt(sc);
                emit_pyro_p(3u, pt + Vec3{0.0f, 0.85f * sc, 0.0f},
                            {std::cos(a) * std::cos(e) * sp, std::sin(e) * sp, std::sin(a) * std::cos(e) * sp},
                            pyro_rr(0.16f, 0.32f) * std::clamp(sc, 0.6f, 1.5f), 0.26f * std::clamp(sc, 0.6f, 1.5f),
                            pyro_rr(0.9f, 2.2f), pyro_rr(0.35f, 1.15f), 0.35f, -18.0f);
            }
        }

        // Layer 4: 9–12 Ballistic Arcing Smoke-Trailing Streamers (signature curving dark smoke trails + spark tips!)
        const int n_tr = (style == 0) ? 9 : 12;
        for (int i = 0; i < n_tr; ++i) {
            const bool low = (i >= n_tr - 2);
            const f32 a = pyro_rr(0.0f, 6.2831853f);
            const f32 e = low ? pyro_rr(0.22f, 0.56f) : pyro_rr(0.86f, 1.38f);
            const f32 sp = (low ? pyro_rr(30.0f, 52.0f) : pyro_rr(26.0f, 48.0f)) * std::sqrt(sc);
            PyroSmokeTrailer tr{};
            tr.pos = {pt.x, pt.y + (low ? 0.6f : 1.2f) * sc, pt.z};
            tr.vel = {std::cos(a) * std::cos(e) * sp, std::sin(e) * sp, std::sin(a) * std::cos(e) * sp};
            tr.t = 0.0f;
            tr.life = low ? pyro_rr(0.65f, 1.10f) : pyro_rr(1.40f, 2.30f);
            tr.acc = 0.0f;
            tr.scale = sc;
            tr.low = low;
            es.pyro_trailers.push_back(tr);
        }
    }

    void fire_pyro_scheduled_event(const PyroScheduledEvent& ev) {
        const f32 sc = ev.scale;
        const Vec3& pt = ev.pos;
        if (ev.kind == 0u) {
            // 6 staggered 3D fireball lobes climbing into a towering billowing inferno!
            static constexpr f32 kLobes[6][4] = {
                { 0.0f,  3.0f,  0.0f, 3.6f},
                {-2.6f,  7.0f,  0.8f, 4.0f},
                { 2.9f,  8.8f, -1.0f, 4.2f},
                { 0.0f, 11.8f,  0.0f, 4.8f},
                {-2.0f, 14.8f,  1.3f, 3.8f},
                { 2.2f, 15.8f, -1.1f, 3.5f},
            };
            const int k = std::clamp(ev.index, 0, 5);
            const f32 lx = kLobes[k][0] * sc, ly = kLobes[k][1] * sc, lz = kLobes[k][2] * sc, lr = kLobes[k][3] * sc;
            const int n = (k == 0) ? 16 : 13;
            const f32 life_mul = (ev.style == 1) ? 0.75f : 1.0f;
            for (int i = 0; i < n; ++i) {
                Vec3 d{pyro_rr(-1.0f, 1.0f), pyro_rr(-0.6f, 1.0f), pyro_rr(-1.0f, 1.0f)};
                const f32 dl = std::max(math::length(d), 1e-4f);
                d = d * (1.0f / dl);
                const f32 q = std::cbrt(pyro_rand01()) * lr * 0.75f;
                emit_pyro_p(0u,
                            {pt.x + lx + d.x * q, pt.y + ly + d.y * q, pt.z + lz + d.z * q},
                            {d.x * pyro_rr(2.0f, 5.5f) * sc + lx * 0.35f,
                             (d.y * pyro_rr(1.0f, 3.5f) + pyro_rr(5.5f, 11.0f)) * sc,
                             d.z * pyro_rr(2.0f, 5.5f) * sc + lz * 0.35f},
                            lr * pyro_rr(0.48f, 0.72f), lr * pyro_rr(1.10f, 1.50f),
                            pyro_rr(1.5f, 2.4f) * life_mul, pyro_rr(1.1f, 1.5f), 1.9f, 3.4f);
            }
        } else if (ev.kind == 1u) {
            // Vertical roaring flame stem feeding the fireball column
            const f32 ky = static_cast<f32>(ev.index) * 1.05f * sc;
            for (int i = 0; i < 7; ++i) {
                emit_pyro_p(0u,
                            {pt.x + pyro_rr(-1.3f, 1.3f) * sc, pt.y + ky + pyro_rr(0.0f, 0.9f) * sc, pt.z + pyro_rr(-1.3f, 1.3f) * sc},
                            {pyro_rr(-2.6f, 2.6f) * sc, pyro_rr(8.5f, 18.5f) * sc, pyro_rr(-2.6f, 2.6f) * sc},
                            2.2f * sc, pyro_rr(4.0f, 5.8f) * sc, pyro_rr(0.8f, 1.3f), pyro_rr(1.2f, 1.5f), 2.2f, 5.5f);
            }
        } else if (ev.kind == 2u) {
            // 9 staggered tiers of towering dark pyroclastic charcoal smoke!
            const f32 h = static_cast<f32>(ev.index) / 10.0f;
            const f32 r = (1.6f + h * 2.5f) * sc;
            const f32 ky = static_cast<f32>(ev.index) * 1.15f * sc;
            const u8 tp = (ev.style == 2) ? 2u : 1u;
            for (int i = 0; i < 7; ++i) {
                emit_pyro_p(tp,
                            {pt.x + pyro_rr(-r, r), pt.y + ky + pyro_rr(0.0f, 2.2f) * sc, pt.z + pyro_rr(-r, r)},
                            {pyro_rr(-3.2f, 3.2f) * sc, pyro_rr(4.5f, 10.5f) * sc, pyro_rr(-3.2f, 3.2f) * sc},
                            pyro_rr(2.3f, 3.6f) * sc, pyro_rr(8.0f, 13.0f) * sc,
                            pyro_rr(5.0f, 8.0f), (ev.style == 2) ? pyro_rr(0.45f, 0.85f) : pyro_rr(0.0f, 0.14f), 0.65f, 1.45f);
            }
        } else if (ev.kind == 3u) {
            // Secondary billowing Mach-stem ground dust waves
            for (int i = 0; i < 9; ++i) {
                const f32 a = pyro_rr(0.0f, 6.2831853f);
                const f32 s = pyro_rr(6.0f, 17.0f) * sc;
                const f32 rr_d = pyro_rr(1.0f, 4.5f) * sc;
                emit_pyro_p(2u,
                            {pt.x + std::cos(a) * rr_d, pt.y + 0.85f * sc, pt.z + std::sin(a) * rr_d},
                            {std::cos(a) * s, pyro_rr(2.2f, 7.5f) * sc, std::sin(a) * s},
                            2.5f * sc, pyro_rr(8.5f, 14.0f) * sc, pyro_rr(2.8f, 4.8f), pyro_rr(0.75f, 1.0f), 1.3f, 0.40f);
            }
        }
    }

    // Master Realistic Explosion Trigger: drives Pyro Fireball (0.15ms) / AAA 128^3 Vol / 3D Fluid + Fracture + Jolt 5.2!
    void trigger_realistic_explosion(renderer::WorldRenderer& world, const Vec3& pos,
                                     f32 tnt_override = -1.0f, f32 radius_override = -1.0f,
                                     int preset_override = -1, bool from_smart_actor = false) {
        if (!exp_studio_.initialized) apply_explosion_preset(exp_studio_.active_preset);
        const int saved_preset = exp_studio_.active_preset;
        if (preset_override >= 0 && preset_override <= 7) {
            apply_explosion_preset(preset_override);
        }
        auto& es = exp_studio_;
        const f32 tnt = (tnt_override > 0.0f) ? tnt_override : es.tnt_kg;
        const f32 rad = (radius_override > 0.0f) ? radius_override : es.blast_radius;
        const f32 prev_rad = es.blast_radius;
        es.blast_radius = rad;

        sync_explosion_sim_config(pos, true);
        const u64 seed = 0xE7710510ull ^ (es.detonate_counter++ * 0x9E3779B97F4A7C15ull);
        (void)explosion_sys_.detonate(es.sim_preset, pos, seed);
        es.volume_active_timer = std::max(es.volume_active_timer, explosion_sys_.config().burst_duration + 3.0f);

        // 0. Hybrid AAA (default): TRUE 3D 128^3 Volumetric Fireball & Charcoal Crown + Pyro Dust Ring & Smoke Streamers!
        spawn_aaa_explosion_instance(pos, rad, es.aaa_style, es.look.fire_palette);
        if (es.engine_mode == 0) {
            spawn_pyro_explosion(pos, rad, es.aaa_style);
        }

        // 0b. Auto-Ignite Lingering Post-Explosion 3D Fire for incendiary presets (Fuel/Artillery/Thermobaric/Chemical)
        if (es.auto_lingering_fire && es.aaa_style != 2 &&
            (es.active_preset == 2 || es.active_preset == 3 || es.active_preset == 4 || es.active_preset == 6)) {
            const f32 gy = has_terrain_ground() ? ground_height_at(pos.x, pos.z) : destructible_ground_y_;
            const Vec3 fpos{pos.x, (std::abs(pos.y - gy) < 1.5f) ? gy : pos.y, pos.z};
            const int fp = (es.active_preset == 6) ? 5 : 1; // Oil Pool or Chemical Blaze
            spawn_volumetric_fire(fpos, std::clamp(rad * 0.16f, 0.55f, 1.85f),
                                  std::clamp(rad * 0.34f, 1.45f, 3.60f), fp, 18.0f);
        }

        // 1. Mach-Stem Ground Dust Skirt & Shrapnel Chips (Houdini mesh chips for close-up physical rubble)
        emit_houdini_blast_plume(pos, std::clamp(tnt * 5.0f, 12.0f, 95.0f));

        // 2. Physical Fracture + Jolt 5.2 Rigid Body Radial Blast Impulse
        if (es.enable_physics_impulse && !from_smart_actor) {
            if (fracture_bridge_) {
                fracture_sys_.apply_explosion(pos, tnt);
                fracture_bridge_->update();
            }
            (void)rigid_world_.apply_explosion(pos, rad * 2.1f, tnt * 140.0f, 0.38f, false);
        }

        // 3. Water Surface Shockwave Ripples (when water exists near blast!)
        if (es.enable_water_ripples) {
            for (const auto& we : entities) {
                if (we.visible && we.kind == EntityKind::Water) {
                    const f32 dy = std::abs(pos.y - we.position.y);
                    if (dy < rad * 1.8f) {
                        const f32 str = std::clamp(0.45f + std::sqrt(tnt) * 0.22f, 0.45f, 2.4f);
                        water_fx_impacts_.push_back({{pos.x, pos.z}, 0.0f, str, std::clamp(rad * 0.55f, 1.5f, 8.0f)});
                    }
                    break;
                }
            }
        }

        // 4. Camera Shockwave Trauma + Momentary Chromatic Aberration Pulse
        const f32 cam_d = math::length(pos - script_cam_pos_);
        const f32 atten = std::clamp(1.0f - cam_d / std::max(rad * 7.5f, 45.0f), 0.0f, 1.0f);
        const f32 power_sc = std::clamp(0.55f + std::log2(1.0f + tnt) * 0.20f, 0.55f, 1.85f);
        strike_shake_trauma_ = std::max(strike_shake_trauma_, std::clamp(atten * power_sc * es.camera_shake_mult, 0.0f, 1.4f));
        es.chromatic_shock = std::max(es.chromatic_shock, std::clamp(atten * es.chromatic_shock_gain * power_sc, 0.0f, 1.0f));

        // 5. Sympathetic Chain Reactions (nearby Explosive Barrels / Charges detonate with real blast-wave delay!)
        if (es.enable_chain_reactions) {
            const f32 chain_r = rad * 1.45f;
            for (usize ei = 0; ei < entities.size(); ++ei) {
                const auto& e = entities[ei];
                if (!e.visible || e.smart->destroyed) continue;
                if (e.smart->role != SmartActorRole::ExplosiveBarrel && !e.smart->explosive) continue;
                const f32 d = math::length(e.world_center() - pos);
                if (d > 0.25f && d <= chain_r) {
                    bool already = false;
                    for (const auto& q : es.chain_queue) {
                        if (q.entity_idx == static_cast<int>(ei)) { already = true; break; }
                    }
                    if (!already) {
                        const f32 delay = std::clamp(d / 22.0f + 0.08f, 0.08f, 0.75f);
                        es.chain_queue.push_back({static_cast<int>(ei), delay});
                    }
                }
            }
        }

        world.invalidate_shadows();
        es.blast_radius = prev_rad;
        if (preset_override >= 0 && preset_override <= 7 && saved_preset != preset_override) {
            apply_explosion_preset(saved_preset);
        }
    }

    // Spawn a physical, shootable, chain-reactive red Explosive Barrel right in the scene!
    void spawn_explosive_barrel_prop(renderer::WorldRenderer& world, const Vec3& pos) {
        if (!exp_studio_.initialized) apply_explosion_preset(exp_studio_.active_preset);
        spawn_starter_smart_actor(SmartActorRole::ExplosiveBarrel, pos, 0.0f, world);
        if (!entities.empty()) {
            auto& e = entities.back();
            e.smart->blast_radius = exp_studio_.blast_radius;
            e.smart->blast_tnt_kg = exp_studio_.tnt_kg;
        }
        toast("Spawned Explosive Barrel — shoot in Play Mode, Ignite with Fire, or Detonate for Chain Reactions!");
    }

    // Step AAA explosions, continuous 3D fires, GPU particles, barrel cook-off & submit to WorldRenderer every frame!
    void step_and_submit_explosion_gpu(renderer::WorldRenderer& world, f32 dt) {
        auto& es = exp_studio_;
        const f32 scaled_dt = dt * es.time_scale;
        if (es.chromatic_shock > 0.0f) {
            es.chromatic_shock = std::max(0.0f, es.chromatic_shock - dt * 2.8f);
        }
        if (es.volume_active_timer > 0.0f && !es.timeline_paused) {
            es.volume_active_timer = std::max(0.0f, es.volume_active_timer - scaled_dt);
        }

        // Compute coupled scene wind vector
        Vec3 wind_vel{0.0f, 0.0f, 0.0f};
        if (es.couple_wind) {
            const f32 wrad = math::radians(wind_env.direction_deg);
            const f32 wspd = std::clamp(wind_env.strength * 0.14f, 0.0f, 14.0f);
            wind_vel = {std::cos(wrad) * wspd, 0.15f * wspd, std::sin(wrad) * wspd};
        }

        // 1. Step sympathetic chain-reaction queue
        for (usize i = 0; i < es.chain_queue.size();) {
            es.chain_queue[i].delay -= scaled_dt;
            if (es.chain_queue[i].delay <= 0.0f) {
                const int eidx = es.chain_queue[i].entity_idx;
                es.chain_queue.erase(es.chain_queue.begin() + static_cast<std::ptrdiff_t>(i));
                if (eidx >= 0 && eidx < static_cast<int>(entities.size()) && !entities[static_cast<usize>(eidx)].smart->destroyed) {
                    detonate_smart_actor(eidx, world, 1);
                }
            } else {
                ++i;
            }
        }

        // 2. Step live AAA explosions + Timeline Loop / Pause
        for (usize i = 0; i < es.aaa_blasts.size();) {
            auto& b = es.aaa_blasts[i];
            if (!es.timeline_paused) {
                b.age += scaled_dt;
                if (b.age >= b.duration) {
                    if (es.timeline_loop && i == es.aaa_blasts.size() - 1u) {
                        b.age = std::fmod(b.age, b.duration);
                        aaa_reset_sim(b);
                    } else {
                        es.aaa_blasts.erase(es.aaa_blasts.begin() + static_cast<std::ptrdiff_t>(i));
                        continue;
                    }
                }
            }
            aaa_sim_to(b, b.age, wind_vel);
            ++i;
        }
        if (!es.aaa_blasts.empty()) {
            es.timeline_scrub_t = es.aaa_blasts.back().age;
        }

        // 3. Step live Continuous 3D Fires (fade lingering fires + cook off nearby Explosive Barrels!)
        for (usize fi = 0; fi < es.live_fires.size();) {
            auto& lf = es.live_fires[fi];
            if (!es.timeline_paused) {
                lf.age += scaled_dt;
                if (lf.remaining_sec > 0.0f) {
                    lf.remaining_sec -= scaled_dt;
                    if (lf.remaining_sec <= 0.0f) {
                        es.live_fires.erase(es.live_fires.begin() + static_cast<std::ptrdiff_t>(fi));
                        continue;
                    }
                }
                // Fire cooks off nearby Explosive Barrels after ~2.4s of heat exposure!
                if (es.enable_chain_reactions) {
                    lf.cook_timer += scaled_dt;
                    if (lf.cook_timer >= 0.45f) {
                        lf.cook_timer = 0.0f;
                        const f32 cook_r = lf.radius * 2.2f + 1.4f;
                        for (usize ei = 0; ei < entities.size(); ++ei) {
                            const auto& e = entities[ei];
                            if (!e.visible || e.smart->destroyed) continue;
                            if (e.smart->role != SmartActorRole::ExplosiveBarrel && !e.smart->explosive) continue;
                            if (math::length(e.world_center() - lf.position) <= cook_r) {
                                bool queued = false;
                                for (const auto& q : es.chain_queue) {
                                    if (q.entity_idx == static_cast<int>(ei)) { queued = true; break; }
                                }
                                if (!queued) es.chain_queue.push_back({static_cast<int>(ei), 2.2f});
                            }
                        }
                    }
                }
            }
            ++fi;
        }

        // 4. Build AAA Explosion GPU instances, Volumetric Fire GPU emitters & Velocity-Stretched GPU Particles!
        std::vector<renderer::WorldRenderer::AaaExplosionInstance> gpu_blasts;
        gpu_blasts.reserve(es.aaa_blasts.size());
        std::vector<renderer::WorldRenderer::ExplosionParticleGpu> gpu_parts;
        gpu_parts.reserve(es.aaa_blasts.size() * kAaaParticlesPerBlast + es.live_fires.size() * 44u);

        for (const auto& b : es.aaa_blasts) {
            const auto cv = aaa_eval_curves(b.age, b.style, b.scale);
            renderer::WorldRenderer::AaaExplosionInstance inst{};
            inst.ground_pos = b.ground_pos;
            inst.radius = cv.R;
            inst.cy = cv.cy;
            inst.heat = cv.heat;
            inst.cover = cv.cover;
            inst.fade = cv.fade;
            inst.erode = cv.erode;
            inst.flash = cv.flash;
            inst.dust_radius = cv.Rd;
            inst.dust_height = cv.dustH;
            inst.dust_fade = cv.dustFade;
            inst.glow = cv.glow;
            inst.noise_scale = 0.40f / std::max(b.scale, 0.40f);
            inst.age = b.age;
            inst.jet_len = cv.jetLen;
            inst.jet_fade = cv.jetFade;
            inst.alb_k = cv.albK;
            inst.jet_alb = cv.jetAlb;
            inst.seed = b.seed;
            inst.shock_radius = cv.shockR;
            inst.shock_strength = cv.shockStr;
            inst.dirt_mode = (b.style == 2);
            inst.tower = b.tower;
            gpu_blasts.push_back(inst);

            // Extrapolate deterministic particle pool past last fixed 1/120s step for silky slow-motion!
            const f32 ex = std::max(0.0f, b.age - b.sim_t);
            const bool day = (sky.sun_hour >= 6.0f && sky.sun_hour <= 19.0f);
            for (const auto& p : b.particles) {
                const f32 age = b.age - p.t0;
                if (age < 0.0f || age > p.life) continue;
                const f32 k = age / std::max(p.life, 1e-4f);
                const Vec3 wpos{
                    b.ground_pos.x + p.pos.x + p.vel.x * ex,
                    std::max(b.ground_pos.y + 0.01f, b.ground_pos.y + p.pos.y + p.vel.y * ex),
                    b.ground_pos.z + p.pos.z + p.vel.z * ex
                };
                f32 sh = 0.025f;
                f32 sz = p.size;
                Vec3 col{1.0f, 0.5f, 0.1f};
                f32 rot = 0.0f;
                if (p.kind == 0u) {
                    const f32 h = std::pow(std::max(0.0f, 1.0f - k), 1.5f);
                    const f32 I = (11.0f * h + 0.35f) * (0.75f + 0.25f * std::sin(age * 37.0f + p.rnd * 90.0f));
                    col = aaa_palette_spark_color(I, h, b.palette);
                    sh = 0.032f;
                    sz *= (1.0f - 0.5f * k);
                } else if (p.kind == 1u) {
                    const f32 I = (day ? 6.5f : 3.5f) * std::sin(math::kPi * std::min(1.0f, k * 1.05f)) *
                                  (0.55f + 0.45f * std::sin(age * 17.0f + p.rnd * 50.0f));
                    col = aaa_palette_spark_color(I, 0.30f, b.palette);
                    sh = 0.014f;
                } else {
                    const f32 rim = 0.015f + 0.08f * cv.glow;
                    const f32 base = day ? 0.055f : 0.014f;
                    col = {base + rim, base * 0.9f + rim * 0.42f, base * 0.85f + rim * 0.10f};
                    sh = 0.014f;
                    if (b.style == 2) {
                        const f32 k2 = 0.6f + 0.8f * p.rnd;
                        col = {0.095f * k2, 0.062f * k2, 0.035f * k2};
                        sh = 0.006f;
                    }
                    rot = p.rnd * 6.2832f + age * (2.0f + 8.0f * p.rnd) * std::min(1.0f, math::length(p.vel));
                }
                renderer::WorldRenderer::ExplosionParticleGpu gp{};
                gp.pos_a_size[0] = wpos.x; gp.pos_a_size[1] = wpos.y; gp.pos_a_size[2] = wpos.z; gp.pos_a_size[3] = sz;
                gp.pos_b_type[0] = wpos.x - p.vel.x * sh;
                gp.pos_b_type[1] = std::max(b.ground_pos.y, wpos.y - p.vel.y * sh);
                gp.pos_b_type[2] = wpos.z - p.vel.z * sh;
                gp.pos_b_type[3] = static_cast<f32>(p.kind);
                gp.color_rot[0] = col.x; gp.color_rot[1] = col.y; gp.color_rot[2] = col.z; gp.color_rot[3] = rot;
                gpu_parts.push_back(gp);
            }
        }

        // Build Continuous 3D Volumetric Fire GPU emitters + curling rising embers!
        std::vector<renderer::WorldRenderer::VolumetricFireEmitter> gpu_fires;
        gpu_fires.reserve(es.live_fires.size());
        for (const auto& lf : es.live_fires) {
            const f32 life_fade = (lf.remaining_sec > 0.0f && lf.remaining_sec < 3.0f)
                ? std::clamp(lf.remaining_sec / 3.0f, 0.0f, 1.0f)
                : 1.0f;
            const f32 grow_in = std::clamp(lf.age * 2.5f, 0.15f, 1.0f);
            const f32 sc_fade = life_fade * grow_in;
            renderer::WorldRenderer::VolumetricFireEmitter fe{};
            fe.position = lf.position;
            fe.radius = lf.radius * (0.55f + 0.45f * sc_fade);
            fe.height = lf.height * (0.45f + 0.55f * sc_fade);
            fe.intensity = lf.intensity * sc_fade;
            fe.smoke_ratio = lf.smoke_ratio;
            fe.palette = lf.palette;
            fe.seed = lf.seed;
            fe.flicker_speed = lf.flicker_speed;
            fe.wind_bend = lf.wind_bend;
            fe.soot_darkness = lf.soot_darkness;
            gpu_fires.push_back(fe);

            // Procedural rising embers for each live fire (deterministic continuous stream!)
            const u32 n_emb = 36u;
            for (u32 ei = 0u; ei < n_emb; ++ei) {
                const f32 fi = static_cast<f32>(ei);
                const f32 period = 1.6f + std::fmod(fi * 0.37f + lf.seed, 1.9f);
                const f32 phase = std::fmod(lf.age * (0.85f + 0.25f * lf.flicker_speed) + fi * 0.618f * period + lf.seed, period);
                const f32 k = phase / period; // 0..1 lifetime
                const f32 ang = fi * 2.39996f + lf.seed * 7.0f + k * 2.8f;
                const f32 rad_r = lf.radius * (0.15f + 0.85f * std::fmod(fi * 0.431f, 1.0f)) * (1.0f + 0.65f * k);
                const f32 rise_h = k * (lf.height * 2.15f + 1.2f);
                const f32 sway = 0.28f * std::sin(phase * 3.8f + fi * 1.9f);
                const Vec3 epos{
                    lf.position.x + std::cos(ang) * rad_r + wind_vel.x * 0.22f * lf.wind_bend * phase + sway,
                    lf.position.y + 0.12f + rise_h,
                    lf.position.z + std::sin(ang) * rad_r + wind_vel.z * 0.22f * lf.wind_bend * phase + 0.22f * std::cos(phase * 3.1f + fi)
                };
                const Vec3 evel{
                    wind_vel.x * 0.22f * lf.wind_bend - std::sin(ang) * 0.6f,
                    (lf.height * 2.15f + 1.2f) / period,
                    wind_vel.z * 0.22f * lf.wind_bend + std::cos(ang) * 0.6f
                };
                const f32 I = 5.5f * sc_fade * std::sin(math::kPi * k) * (0.65f + 0.35f * std::sin(lf.age * 19.0f + fi * 11.0f));
                const u8 epal = (lf.palette >= 0 && lf.palette <= 4) ? static_cast<u8>(lf.palette) : es.look.fire_palette;
                const Vec3 ecol = aaa_palette_spark_color(I, 0.35f * (1.0f - k), epal);
                renderer::WorldRenderer::ExplosionParticleGpu gp{};
                gp.pos_a_size[0] = epos.x; gp.pos_a_size[1] = epos.y; gp.pos_a_size[2] = epos.z;
                gp.pos_a_size[3] = (0.011f + 0.010f * std::fmod(fi * 0.29f, 1.0f)) * (1.0f - 0.4f * k);
                gp.pos_b_type[0] = epos.x - evel.x * 0.024f;
                gp.pos_b_type[1] = epos.y - evel.y * 0.024f;
                gp.pos_b_type[2] = epos.z - evel.z * 0.024f;
                gp.pos_b_type[3] = 1.0f; // glowing ember
                gp.color_rot[0] = ecol.x; gp.color_rot[1] = ecol.y; gp.color_rot[2] = ecol.z; gp.color_rot[3] = 0.0f;
                gpu_parts.push_back(gp);
            }
        }
        es.last_gpu_particle_count = static_cast<u32>(gpu_parts.size());

        // 4b. Step Hollywood Pyro Fireball Pool, Staggered Lobes, Ballistic Smoke Streamers & Continuous Pyro Fire!
        std::vector<renderer::WorldRenderer::PyroSpriteGpu> gpu_pyro;
        if (!es.timeline_paused) {
            es.pyro_fire_light *= std::exp(-scaled_dt * 0.90f);
            if (es.pyro_fire_light < 0.005f) es.pyro_fire_light = 0.0f;

            // Fire scheduled staggered multi-lobe bursts (`at(delay, ...)`)
            for (usize ei = 0; ei < es.pyro_events.size();) {
                es.pyro_events[ei].delay -= scaled_dt;
                if (es.pyro_events[ei].delay <= 0.0f) {
                    const PyroScheduledEvent ev = es.pyro_events[ei];
                    es.pyro_events.erase(es.pyro_events.begin() + static_cast<std::ptrdiff_t>(ei));
                    fire_pyro_scheduled_event(ev);
                } else {
                    ++ei;
                }
            }

            // Step ballistic smoke-trailing streamers (arcing debris leaving black smoke ribbons + spark heads!)
            for (usize ti = 0; ti < es.pyro_trailers.size();) {
                auto& tr = es.pyro_trailers[ti];
                tr.t += scaled_dt;
                tr.vel.y -= 18.0f * scaled_dt;
                tr.pos = tr.pos + tr.vel * scaled_dt;
                const f32 gy = has_terrain_ground() ? ground_height_at(tr.pos.x, tr.pos.z) : destructible_ground_y_;
                if (tr.t > tr.life || tr.pos.y < gy) {
                    es.pyro_trailers.erase(es.pyro_trailers.begin() + static_cast<std::ptrdiff_t>(ti));
                    continue;
                }
                tr.acc += scaled_dt;
                const f32 every = tr.low ? 0.042f : 0.075f;
                const f32 sc = tr.scale;
                while (tr.acc >= every) {
                    tr.acc -= every;
                    if (tr.low) {
                        emit_pyro_p(1u, tr.pos, {pyro_rr(-0.3f, 0.3f), pyro_rr(0.0f, 0.6f), pyro_rr(-0.3f, 0.3f)},
                                    0.45f * sc, pyro_rr(1.3f, 1.9f) * sc, pyro_rr(1.2f, 1.8f), 0.12f, 0.9f, 0.30f);
                    } else {
                        emit_pyro_p(1u, tr.pos, {pyro_rr(-0.25f, 0.25f), pyro_rr(0.0f, 0.5f), pyro_rr(-0.25f, 0.25f)},
                                    0.38f * sc, pyro_rr(1.1f, 1.6f) * sc, pyro_rr(1.6f, 2.4f), 0.10f, 0.8f, 0.35f);
                    }
                }
                // Blazing spark head on the flying streamer
                emit_pyro_p(3u, tr.pos, tr.vel, (tr.low ? 0.55f : 0.42f) * std::clamp(sc, 0.6f, 1.6f),
                            0.65f * std::clamp(sc, 0.6f, 1.6f), 0.055f, 0.85f, 0.0f, 0.0f);
                ++ti;
            }

            // (Continuous 3D Fires are rendered in true 3D volumetric fire via AAA 128^3 Half-Res + rising embers!)

            // Integrate all alive Pyro particles
            for (auto& p : es.pyro_pool) {
                if (!p.alive) continue;
                p.age += scaled_dt / p.life;
                if (p.age >= 1.0f) { p.alive = false; continue; }
                const f32 drag_f = std::exp(-p.drag * scaled_dt);
                const f32 w_mul = (p.type == 1u || p.type == 2u) ? 0.22f : ((p.type == 0u) ? 0.08f : 0.04f);
                p.vel.x = p.vel.x * drag_f + wind_vel.x * w_mul * scaled_dt;
                p.vel.y = p.vel.y * drag_f + p.buoy * scaled_dt;
                p.vel.z = p.vel.z * drag_f + wind_vel.z * w_mul * scaled_dt;
                p.pos = p.pos + p.vel * scaled_dt;
                const f32 gy = has_terrain_ground() ? ground_height_at(p.pos.x, p.pos.z) : destructible_ground_y_;
                if (p.type == 1u || p.type == 2u) {
                    const f32 floor_y = gy + p.s0 * 0.28f;
                    if (p.pos.y < floor_y) { p.pos.y = floor_y; if (p.vel.y < 0.0f) p.vel.y = 0.0f; }
                } else if (p.type == 3u && p.pos.y < gy) {
                    p.alive = false;
                }
            }
        }

        // Pack all alive Pyro sprites for GPU (back-to-front sorted per camera inside WorldRenderer!)
        const f32 live_fire_fl = std::max(es.pyro_fire_light, es.live_fires.empty() ? 0.0f : 0.45f);
        gpu_pyro.reserve(512u);
        for (const auto& p : es.pyro_pool) {
            if (!p.alive) continue;
            const f32 e = 1.0f - (1.0f - p.age) * (1.0f - p.age); // quadratic ease-out bloom!
            const f32 sz = p.s0 + (p.s1 - p.s0) * e;
            renderer::WorldRenderer::PyroSpriteGpu gs{};
            gs.pos_size[0] = p.pos.x; gs.pos_size[1] = p.pos.y; gs.pos_size[2] = p.pos.z; gs.pos_size[3] = sz;
            gs.age_sd_ty_ex[0] = p.age; gs.age_sd_ty_ex[1] = p.seed; gs.age_sd_ty_ex[2] = static_cast<f32>(p.type); gs.age_sd_ty_ex[3] = p.ex;
            gs.vel_fireL[0] = p.vel.x; gs.vel_fireL[1] = p.vel.y; gs.vel_fireL[2] = p.vel.z; gs.vel_fireL[3] = live_fire_fl;
            gpu_pyro.push_back(gs);
        }
        es.last_pyro_sprite_count = static_cast<u32>(gpu_pyro.size());

        // 5. Submit Hybrid AAA (TRUE 3D 128^3 Half-Res Volumetric Fireball + Pyro Ground Dust Ring, Flash, Sparks & Arcing Smoke Streamers!)
        renderer::WorldRenderer::ExplosionLookSettings look = es.look;
        look.wind_vel = wind_vel;
        look.use_aaa_procedural = (es.engine_mode != 2);
        if (es.engine_mode == 0) {
            world.submit_pyro_sprites(gpu_pyro, look);
        } else {
            world.submit_pyro_sprites({}, look);
        }

        if (es.engine_mode == 0 || es.engine_mode == 1) {
            world.submit_aaa_explosions(gpu_blasts, gpu_fires, gpu_parts, look);
        } else {
            world.submit_aaa_explosions({}, {}, {}, look);
        }

        const physics::ExplosionFramePlan plan = explosion_sys_.consume_gpu_plan();
        u32 vis_n = 0u;
        const auto vis_arr = explosion_sys_.visuals(vis_n);
        if (es.engine_mode == 2) {
            world.submit_explosion_frame(plan, look, std::span<const physics::ExplosionVisual>(vis_arr.data(), vis_n));
        } else {
            world.submit_explosion_frame({}, look, {});
        }
    }

    [[nodiscard]] bool is_explosion_studio_open() const noexcept { return win_explosion_studio_.open; }

    void open_explosion_studio(bool dock_split = false) {
        if (!exp_studio_.initialized) apply_explosion_preset(exp_studio_.active_preset);
        win_explosion_studio_.open = true;
        win_explosion_studio_.minimized = false;
        win_explosion_studio_.z_order = ++floating_z_counter_;
        if (dock_split) {
            dock_window_as_tab(13, true);
        }
    }

    void draw_explosion_studio_window(renderer::UiCtx& uictx, renderer::UiOverlay& ui,
                                      const platform::Input& input, f32 sc, bool focused,
                                      bool lmb_dbl, renderer::WorldRenderer& world,
                                      const renderer::Camera& cam) {
        if (!exp_studio_.initialized) apply_explosion_preset(exp_studio_.active_preset);
        if (!uictx.begin_floating_window(win_explosion_studio_, "NOVA Explosion & Fire Studio  (AAA 128^3 Volume + 3D Fire)",
                                         renderer::UiIcon::Sun, Vec4{1.00f, 0.46f, 0.16f, 1.0f}, floating_z_counter_,
                                         focused, lmb_dbl, 0.0f)) {
            return;
        }
        (void)input;
        auto& es = exp_studio_;
        const Vec4 col_bg   = {0.068f, 0.074f, 0.094f, 1.0f};
        const Vec4 col_card = {0.095f, 0.106f, 0.134f, 1.0f};
        const Vec4 col_bdr  = {0.20f, 0.24f, 0.32f, 0.85f};
        const Vec4 col_mut  = {0.62f, 0.67f, 0.76f, 1.0f};
        const Vec4 col_fire = {1.00f, 0.46f, 0.16f, 1.0f};
        const Vec4 col_gold = {0.98f, 0.78f, 0.24f, 1.0f};
        const Vec4 col_cyan = {0.28f, 0.82f, 1.00f, 1.0f};
        const Vec4 col_grn  = {0.26f, 0.86f, 0.56f, 1.0f};
        const Vec4 col_red  = {0.96f, 0.30f, 0.32f, 1.0f};

        const f32 cx = uictx.x;
        const f32 cy = uictx.y;
        const f32 cw = std::max(460.0f * sc, uictx.w);
        const f32 ch = std::max(340.0f * sc, (win_explosion_studio_.y + win_explosion_studio_.h) * sc - cy - 6.0f * sc);

        auto detonate_target_pos = [&]() -> Vec3 {
            if (selected >= 0 && selected < static_cast<int>(entities.size())) {
                return entities[static_cast<usize>(selected)].world_center();
            }
            const Vec3 fwd = math::normalize(cam.target - cam.position);
            Vec3 p = cam.position + fwd * 11.0f;
            const f32 gy = has_terrain_ground() ? ground_height_at(p.x, p.z) : destructible_ground_y_;
            p.y = gy;
            return p;
        };

        // ---- ROW 1: TOP ACTION BAR ----
        const f32 bar_h = 28.0f * sc;
        ui.rect_rounded(cx, cy, cw, bar_h, 6.0f * sc, col_bg, col_bdr, 1.0f * sc);
        f32 bx = cx + 5.0f * sc;
        const f32 by = cy + 3.0f * sc;
        const f32 bh = bar_h - 6.0f * sc;

        const f32 w_det = 82.0f * sc;
        if (uictx.button_at(bx, by, w_det, bh, "DETONATE!", true, col_fire, 9.8f,
                            "Trigger AAA 128^3 Volumetric Explosion at Selected Object (or 11m ahead)")) {
            const Vec3 p = detonate_target_pos();
            es.timeline_paused = false;
            trigger_realistic_explosion(world, p);
            toast(std::format("DETONATED! ({:.1f} kg TNT | {:.1f}m | AAA 128^3 Volume)", es.tnt_kg, es.blast_radius));
        }
        bx += w_det + 4.0f * sc;

        const f32 w_clk = 86.0f * sc;
        if (uictx.button_at(bx, by, w_clk, bh, es.click_to_detonate ? "Boom: ON" : "Click-Boom",
                            es.click_to_detonate, col_red, 9.4f,
                            "Left-click anywhere in 3D Viewport to detonate on impact!")) {
            es.click_to_detonate = !es.click_to_detonate;
            if (es.click_to_detonate) {
                es.click_to_ignite = false;
                sgb_active_ = false;
                mesh_edit.active = false;
                toast("Click-to-Detonate ON — Click anywhere on ground/buildings in 3D Viewport!");
            }
        }
        bx += w_clk + 4.0f * sc;

        const f32 w_sf = 62.0f * sc;
        if (uictx.button_at(bx, by, w_sf, bh, "+ Fire", false, col_gold, 9.4f,
                            "Spawn Continuous 3D Volumetric Fire right in front of camera (or at selected object)")) {
            const Vec3 p = detonate_target_pos();
            spawn_volumetric_fire(p);
            toast(std::format("Spawned 3D Volumetric Fire ({} active)", es.live_fires.size()));
        }
        bx += w_sf + 4.0f * sc;

        const f32 w_ig = 82.0f * sc;
        if (uictx.button_at(bx, by, w_ig, bh, es.click_to_ignite ? "Ignite: ON" : "Click-Ignite",
                            es.click_to_ignite, col_gold, 9.4f,
                            "Left-click anywhere in 3D Viewport to place live 3D Volumetric Fire!")) {
            es.click_to_ignite = !es.click_to_ignite;
            if (es.click_to_ignite) {
                es.click_to_detonate = false;
                sgb_active_ = false;
                mesh_edit.active = false;
                toast("Click-to-Ignite ON — Click anywhere in 3D Viewport to ignite 3D fire!");
            }
        }
        bx += w_ig + 4.0f * sc;

        const f32 w_bar = 64.0f * sc;
        if (uictx.button_at(bx, by, w_bar, bh, "+ Barrel", false, col_fire, 9.2f,
                            "Spawn shootable, chain-reactive Explosive Barrel in front of camera")) {
            const Vec3 fwd = math::normalize(cam.target - cam.position);
            Vec3 p = cam.position + Vec3{fwd.x, 0.0f, fwd.z} * 5.0f;
            p.y = has_terrain_ground() ? ground_height_at(p.x, p.z) : destructible_ground_y_;
            spawn_explosive_barrel_prop(world, p);
        }
        bx += w_bar + 4.0f * sc;

        const f32 w_raid = 72.0f * sc;
        if (uictx.button_at(bx, by, w_raid, bh, "Air Raid x6", false, col_cyan, 9.2f,
                            "Drop 6 staggered HE bombs with dark dirt ejecta spikes!")) {
            const Vec3 c = detonate_target_pos();
            es.timeline_paused = false;
            sync_explosion_sim_config(c, true);
            explosion_sys_.schedule_air_raid(c, 6u, std::max(es.blast_radius * 2.2f, 14.0f), 0.42f,
                                             0xA17A1Dull ^ (es.detonate_counter++ * 997ull));
            es.volume_active_timer = 16.0f;
            strike_air_raid_active_ = true;
            toast("Air Raid Inbound (6 staggered AAA volumetric impacts)!");
        }
        bx += w_raid + 4.0f * sc;

        const f32 w_clr = std::max(46.0f * sc, (cx + cw - 5.0f * sc) - bx);
        if (w_clr >= 40.0f * sc &&
            uictx.button_at(bx, by, w_clr, bh, "Clear", false, col_mut, 9.2f, "Clear all explosions & extinguish all fires")) {
            explosion_sys_.reset();
            world.reset_explosion_gpu();
            es.aaa_blasts.clear();
            es.live_fires.clear();
            es.pyro_pool.clear();
            es.pyro_events.clear();
            es.pyro_trailers.clear();
            es.pyro_fire_light = 0.0f;
            es.chain_queue.clear();
            es.volume_active_timer = 0.0f;
            es.chromatic_shock = 0.0f;
            es.timeline_scrub_t = 0.0f;
            toast("Cleared all explosions & extinguished all 3D fires");
        }

        // ---- ROW 2: DIRECTOR TIMELINE SCRUBBER + ENGINE MODE SWITCH ----
        const f32 tly = cy + bar_h + 4.0f * sc;
        const f32 tlh = 26.0f * sc;
        ui.rect_rounded(cx, tly, cw, tlh, 5.0f * sc, col_bg, col_bdr, 1.0f * sc);
        f32 tx = cx + 5.0f * sc;
        const f32 tby = tly + 3.0f * sc;
        const f32 tbh = tlh - 6.0f * sc;

        const f32 w_pp = 52.0f * sc;
        if (uictx.button_at(tx, tby, w_pp, tbh, es.timeline_paused ? "Play" : "Pause", es.timeline_paused, col_gold, 9.2f,
                            "Freeze explosion in mid-air to orbit 360 around the 128^3 3D volume!")) {
            es.timeline_paused = !es.timeline_paused;
        }
        tx += w_pp + 4.0f * sc;

        const f32 w_lp = 46.0f * sc;
        if (uictx.button_at(tx, tby, w_lp, tbh, "Loop", es.timeline_loop, col_cyan, 9.2f,
                            "Loop active AAA explosion continuously for look-dev tuning")) {
            es.timeline_loop = !es.timeline_loop;
        }
        tx += w_lp + 6.0f * sc;

        const f32 w_eng = 114.0f * sc;
        const f32 scrub_w = std::max(90.0f * sc, (cx + cw - w_eng - 10.0f * sc) - tx);
        f32 scrub_v = es.timeline_scrub_t;
        uictx.x = tx;
        uictx.y = tby;
        uictx.w = scrub_w;
        if (uictx.property_slider(8890, "Timeline", scrub_v, 0.0f, kAaaDuration - 0.02f, col_fire, "%.2fs")) {
            es.timeline_scrub_t = scrub_v;
            if (es.aaa_blasts.empty()) {
                spawn_aaa_explosion_instance(detonate_target_pos(), es.blast_radius, es.aaa_style, es.look.fire_palette);
            }
            es.aaa_blasts.back().age = scrub_v;
            es.timeline_paused = true;
        }

        const f32 eng_x = cx + cw - w_eng - 5.0f * sc;
        static constexpr const char* kEngNames[3] = {"Hybrid AAA", "AAA 128^3 Vol", "3D Fluid Grid"};
        const Vec4 kEngCols[3] = {col_fire, col_gold, col_cyan};
        if (uictx.button_at(eng_x, tby, w_eng, tbh,
                            kEngNames[std::clamp(es.engine_mode, 0, 2)],
                            true, kEngCols[std::clamp(es.engine_mode, 0, 2)], 9.0f,
                            "Cycle Engine: Hybrid AAA (3D 128^3 Fireball + Dust Ring & Smoke Streamers!) -> AAA 128^3 -> 3D Fluid")) {
            es.engine_mode = (es.engine_mode + 1) % 3;
            es.look.use_aaa_procedural = (es.engine_mode != 2);
            toast(std::format("Explosion Engine: {}", kEngNames[es.engine_mode]));
        }

        // ---- ROW 3: LIVE TELEMETRY STRIP ----
        const f32 ty = tly + tlh + 4.0f * sc;
        const f32 th = 19.0f * sc;
        ui.rect_rounded(cx, ty, cw, th, 4.0f * sc, col_bg, col_bdr, 1.0f * sc);
        ui.text(cx + 8.0f * sc, ty + 3.5f * sc,
                std::format("{}  |  Pyro Puffs: {}  |  3D Fires: {}/{}  |  Sparks/Debris: {}  |  Time: {:.2f}x  |  GPU: {}",
                            kEngNames[std::clamp(es.engine_mode, 0, 2)],
                            es.last_pyro_sprite_count, es.live_fires.size(), kMaxLiveFires,
                            es.last_gpu_particle_count, es.time_scale,
                            world.explosion_gpu_active() ? "LIVE" : "IDLE (0.00ms)"),
                9.1f * sc, world.explosion_gpu_active() ? col_fire : col_mut);

        // ---- ROW 4: 8 EXPLOSION PRESETS ----
        const f32 py = ty + th + 5.0f * sc;
        const f32 ph = 22.0f * sc;
        static constexpr const char* kPresetNames[8] = {
            "Grenade", "C4 Charge", "Fuel Barrel", "Artillery", "Thermobaric", "Landmine", "Chemical", "Plasma"
        };
        const f32 pw_each = (cw - 7.0f * 3.0f * sc) / 8.0f;
        for (int pi = 0; pi < 8; ++pi) {
            const f32 px = cx + static_cast<f32>(pi) * (pw_each + 3.0f * sc);
            const Vec4 pcol = (pi == 6) ? col_grn : (pi == 7 ? col_cyan : (pi == 5 ? col_gold : col_fire));
            if (uictx.button_at(px, py, pw_each, ph, kPresetNames[pi], es.active_preset == pi, pcol, 8.9f,
                                "Load physically calibrated explosion preset")) {
                apply_explosion_preset(pi);
                toast(std::format("Explosion Preset: {} ({:.1f} kg TNT)", kPresetNames[pi], es.tnt_kg));
            }
        }

        // ---- ROW 5: 6 CONTINUOUS 3D FIRE PRESETS ----
        const f32 fy = py + ph + 4.0f * sc;
        const f32 fh = 21.0f * sc;
        static constexpr const char* kFirePresetNames[6] = {
            "Fire: Campfire", "Fire: Oil Pool", "Fire: Torch", "Fire: Wreck", "Fire: Gas Jet", "Fire: Chem"
        };
        const f32 fw_each = (cw - 5.0f * 3.0f * sc) / 6.0f;
        for (int fi = 0; fi < 6; ++fi) {
            const f32 fx = cx + static_cast<f32>(fi) * (fw_each + 3.0f * sc);
            const Vec4 fcol = (fi == 5) ? col_grn : (fi == 4 ? col_cyan : col_gold);
            if (uictx.button_at(fx, fy, fw_each, fh, kFirePresetNames[fi], es.active_fire_preset == fi, fcol, 8.7f,
                                "Select 3D Volumetric Fire preset (used by +Fire & Click-Ignite)")) {
                apply_fire_preset(fi);
            }
        }

        // ---- TWO-COLUMN FULL CONTROL DECK ----
        const f32 deck_y = fy + fh + 6.0f * sc;
        const f32 deck_h = std::max(150.0f * sc, (cy + ch) - deck_y);
        const f32 gap = 8.0f * sc;
        const f32 col_w = (cw - gap) * 0.5f;

        auto slider_row = [&](u32 id, const char* lbl, f32& val, f32 mn, f32 mx_v, const Vec4& acc, const char* fmt,
                              f32& rx_pos, f32& ry_pos, f32 rw) {
            if (ry_pos + 19.0f * sc > deck_y + deck_h - 4.0f * sc) return;
            uictx.x = rx_pos;
            uictx.y = ry_pos;
            uictx.w = rw;
            (void)uictx.property_slider(id, lbl, val, mn, mx_v, acc, fmt);
            ry_pos += 20.0f * sc;
        };

        // LEFT COLUMN: Physics, Style, AAA Plume Dynamics & World Side-Effects
        ui.rect_rounded(cx, deck_y, col_w, deck_h, 6.0f * sc, col_card, col_bdr, 1.0f * sc);
        f32 lx = cx + 8.0f * sc;
        f32 ly = deck_y + 6.0f * sc;
        const f32 lw = col_w - 16.0f * sc;
        ui.text(lx, ly, "BLAST DYNAMICS, STYLE & WORLD COUPLING", 9.4f * sc, col_gold);
        ly += 15.0f * sc;

        // 3 AAA Physical Styles Row
        if (ly + 22.0f * sc < deck_y + deck_h) {
            static constexpr const char* kStLbls[3] = {"Fireball", "HE Air Raid", "Dirt Geyser"};
            const f32 sw = (lw - 8.0f * sc) / 3.0f;
            for (int si = 0; si < 3; ++si) {
                if (uictx.button_at(lx + static_cast<f32>(si) * (sw + 4.0f * sc), ly, sw, 19.0f * sc,
                                    kStLbls[si], es.aaa_style == si, si == 2 ? col_gold : col_fire, 8.8f,
                                    "AAA Explosion Archetype (Fireball / HE Ground Burst / Buried Dirt Geyser)")) {
                    es.aaa_style = si;
                }
            }
            ly += 22.0f * sc;
        }

        slider_row(8801, "TNT Mass",       es.tnt_kg,               0.2f, 200.0f, col_fire, "%.1f kg", lx, ly, lw);
        slider_row(8802, "Blast Radius",   es.blast_radius,         1.5f,  24.0f, col_fire, "%.1f m",  lx, ly, lw);
        slider_row(8808, "Slow-Mo Time",   es.time_scale,           0.05f,  1.0f, col_cyan, "%.2fx",   lx, ly, lw);
        slider_row(8809, "Dust Skirt",     es.look.dust_skirt_mult, 0.0f,   2.5f, col_gold, "%.2f",    lx, ly, lw);
        slider_row(8810, "Dirt Jets",      es.look.ejecta_jet_mult, 0.0f,   2.5f, col_gold, "%.2f",    lx, ly, lw);
        slider_row(8811, "Soot Crust",     es.look.soot_cover_mult, 0.0f,   2.0f, col_mut,  "%.2f",    lx, ly, lw);
        slider_row(8812, "Flash Core",     es.look.flash_core_mult, 0.0f,   2.5f, col_gold, "%.2f",    lx, ly, lw);
        slider_row(8813, "Fire Radius",    es.fire_radius,          0.2f,   3.5f, col_fire, "%.2f m",  lx, ly, lw);
        slider_row(8814, "Fire Height",    es.fire_height,          0.6f,   6.0f, col_fire, "%.2f m",  lx, ly, lw);

        // World Side-Effects Toggles (2x3 compact pills)
        auto tog_btn = [&](f32 tx0, f32 ty0, f32 tw, const char* lbl, bool& flag, const Vec4& acc) {
            if (ty0 + 19.0f * sc > deck_y + deck_h - 2.0f * sc) return;
            if (uictx.button_at(tx0, ty0, tw, 18.0f * sc, lbl, flag, acc, 8.6f, lbl)) {
                flag = !flag;
            }
        };
        const f32 tw3 = (lw - 8.0f * sc) / 3.0f;
        tog_btn(lx,                       ly, tw3, "Wind Couple",   es.couple_wind,            col_cyan);
        tog_btn(lx + (tw3 + 4.0f * sc),   ly, tw3, "Fracture+Phys", es.enable_physics_impulse, col_fire);
        tog_btn(lx + (tw3 + 4.0f * sc)*2, ly, tw3, "RT Flash/Fire", es.enable_rt_flash,        col_gold);
        ly += 21.0f * sc;
        tog_btn(lx,                       ly, tw3, "Post-Blast Fire", es.auto_lingering_fire,  col_gold);
        tog_btn(lx + (tw3 + 4.0f * sc),   ly, tw3, "Water Ripples", es.enable_water_ripples,   col_cyan);
        tog_btn(lx + (tw3 + 4.0f * sc)*2, ly, tw3, "Chain React",   es.enable_chain_reactions, col_red);
        ly += 21.0f * sc;
        tog_btn(lx,                       ly, tw3, "Cinematic Plume", es.cinematic_plume,       col_fire);
        tog_btn(lx + (tw3 + 4.0f * sc),   ly, tw3, "Half-Res Smart",  es.look.half_res_volume,  col_cyan);

        // RIGHT COLUMN: Hollywood Volumetric Look, Fire Chemistry & Raymarch Quality
        const f32 rx0 = cx + col_w + gap;
        ui.rect_rounded(rx0, deck_y, col_w, deck_h, 6.0f * sc, col_card, col_bdr, 1.0f * sc);
        f32 rx = rx0 + 8.0f * sc;
        f32 ry = deck_y + 6.0f * sc;
        const f32 rw = col_w - 16.0f * sc;
        ui.text(rx, ry, "HOLLYWOOD LOOK & FIRE CHEMISTRY", 9.4f * sc, col_fire);
        ry += 15.0f * sc;

        // 5 Fire Palettes Row
        {
            static constexpr const char* kPalLbls[5] = {"Natural", "C4 Gold", "Napalm", "Chem", "Plasma"};
            const Vec4 kPalCols[5] = {col_fire, col_gold, col_red, col_grn, col_cyan};
            const f32 palw = (rw - 16.0f * sc) / 5.0f;
            for (u8 pi = 0; pi < 5u; ++pi) {
                if (uictx.button_at(rx + static_cast<f32>(pi) * (palw + 4.0f * sc), ry, palw, 19.0f * sc,
                                    kPalLbls[pi], es.look.fire_palette == pi, kPalCols[pi], 8.6f,
                                    "Switch Blackbody Fire Chemistry Palette")) {
                    es.look.fire_palette = pi;
                    es.fire_palette = static_cast<i32>(pi);
                }
            }
            ry += 22.0f * sc;
        }

        slider_row(8820, "Fire HDR Glow",  es.look.fire_intensity,    0.0f,   4.0f, col_fire, "%.2f", rx, ry, rw);
        slider_row(8821, "Crinkle Detail", es.look.crinkle_detail,    0.0f,   2.0f, col_gold, "%.2f", rx, ry, rw);
        slider_row(8822, "Self-Shadow",    es.look.shadow_strength,   0.0f,   3.0f, col_gold, "%.2f", rx, ry, rw);
        slider_row(8823, "Smoke Density",  es.look.extinction,        0.2f,   4.5f, col_mut,  "%.2f", rx, ry, rw);
        slider_row(8824, "Soot Darkness",  es.look.soot_darkness,     0.0f,   1.0f, col_mut,  "%.2f", rx, ry, rw);
        slider_row(8825, "Internal Glow",  es.look.internal_glow,     0.0f,   3.0f, col_fire, "%.2f", rx, ry, rw);
        slider_row(8826, "Shockwave Dome", es.look.shock_strength,    0.0f,   2.2f, col_cyan, "%.2f", rx, ry, rw);
        slider_row(8827, "Smoke Albedo",   es.look.smoke_brightness,  0.2f,   2.0f, col_mut,  "%.2f", rx, ry, rw);
        slider_row(8828, "Camera Shake",   es.camera_shake_mult,      0.0f,   2.5f, col_red,  "%.2f", rx, ry, rw);
        slider_row(8830, "Fire Smoke",     es.fire_smoke,             0.0f,   2.0f, col_mut,  "%.2f", rx, ry, rw);
        f32 rsteps_f = static_cast<f32>(es.look.ray_steps);
        slider_row(8829, "Raymarch Steps", rsteps_f,                 48.0f, 192.0f, col_cyan, "%.0f", rx, ry, rw);
        es.look.ray_steps = static_cast<u32>(std::round(rsteps_f));

        uictx.end_floating_window(win_explosion_studio_);
    }
