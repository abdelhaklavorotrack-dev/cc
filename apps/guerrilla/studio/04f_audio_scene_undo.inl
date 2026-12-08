    // Decodes .wav (PCM 8/16/24/32-bit, float) and .ogg (Vorbis) through nova::audio; the name stays for the
    // call sites that predate .ogg support.
    static std::shared_ptr<audio::AudioClip> load_wav_clip(const std::filesystem::path& path) {
        std::string err;
        auto clip = audio::load_audio_file(path, &err);
        if (!clip && !err.empty()) NOVA_WARN("Audio", "Could not load {}: {}", path.string(), err);
        return clip;
    }

    void ensure_weapon_audio_loaded() {
        if (weapon_sfx_loaded_) return;
        weapon_sfx_loaded_ = true;
        // Enable NOVA Pro Audio v2 DSP: Binaural HeadModel (ITD+ILD+Pinna), Lookahead Limiter, BS.1770 LUFS,
        // and 8-line Unitary Hadamard FDN Reverb (zero metallic comb ringing!)
        audio::MasterEqConfig eq;
        eq.enabled = false;
        audio_world_.set_master_eq(eq);
        audio::dsp::ReverbProConfig fdn{};
        fdn.rt60 = 0.95f;
        fdn.damping_hz = 5200.0f;
        fdn.predelay_ms = 12.0f;
        fdn.size = 0.90f;
        fdn.wet_db = -16.0f;
        fdn.width = 1.0f;
        fdn.modulation = 0.65f;
        audio_world_.set_reverb_pro(fdn);
        audio_world_.set_binaural_enabled(true);
        audio_world_.set_lookahead_limiter_enabled(true);

        for (const std::filesystem::path& dir : {
                 std::filesystem::path("assets/audio"),
                 std::filesystem::path(NOVA_GUERRILLA_ASSET_DIR) / "audio"}) {
            // The first folder is relative to the working directory and often absent (the exe runs from
            // build/.../Release, whose assets/ has no audio/): skip it quietly instead of warning about a
            // file that is then found in the second folder.
            std::error_code exists_ec;
            if (!std::filesystem::exists(dir / "ak74_fire.wav", exists_ec)) continue;
            if (!ak_fire_clip_)   ak_fire_clip_   = load_wav_clip(dir / "ak74_fire.wav");
            if (!ak_reload_clip_) ak_reload_clip_ = load_wav_clip(dir / "ak74_reload.wav");
            if (ak_fire_clip_ && ak_reload_clip_) {
                NOVA_INFO("Audio", "NOVA Natural Audio: loaded TRUE STEREO AK-74M SFX ({}ch, fire {:.2f}s, reload {:.2f}s)",
                          ak_fire_clip_->channels,
                          static_cast<f64>(ak_fire_clip_->frame_count()) / std::max(ak_fire_clip_->sample_rate, 1u),
                          static_cast<f64>(ak_reload_clip_->frame_count()) / std::max(ak_reload_clip_->sample_rate, 1u));
                break;
            }
        }
        if (!ak_fire_clip_ || !ak_reload_clip_) {
            NOVA_WARN("Audio", "AK-74M SFX not found in assets/audio or {}/audio: using the synthesized sounds",
                      NOVA_GUERRILLA_ASSET_DIR);
        }

        // Synthesize 100% organic, natural 48kHz acoustic Foley & True Stereo Water Pool Ambience!
        constexpr u32 kSR = 48000;
        constexpr f32 kSRf = 48000.0f;
        auto make_rng = [](u32 s) {
            return [s]() mutable noexcept -> f32 {
                s ^= s << 13; s ^= s >> 17; s ^= s << 5;
                return static_cast<f32>(static_cast<i32>(s)) / 2147483648.0f;
            };
        };
        // Paul Kellet high-accuracy Pink Noise (-3 dB/oct natural acoustic noise floor instead of harsh white static!)
        struct PinkNoise {
            f32 b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
            f32 next(f32 white) noexcept {
                b0 = 0.99886f * b0 + white * 0.0555179f;
                b1 = 0.99332f * b1 + white * 0.0750759f;
                b2 = 0.96900f * b2 + white * 0.1538520f;
                b3 = 0.86650f * b3 + white * 0.3104856f;
                b4 = 0.55000f * b4 + white * 0.5329522f;
                b5 = -0.7616f * b5 - white * 0.0168980f;
                const f32 out = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362f) * 0.11f;
                b6 = white * 0.115926f;
                return out;
            }
        };

        // 1) Organic Ballistic Steel Plate Impact (6 inharmonic damped plate modes + lead splat crack — ZERO sine beep!)
        {
            auto c = std::make_shared<audio::AudioClip>();
            c->sample_rate = kSR; c->channels = 1;
            const usize N = kSR * 26 / 100;
            c->mono_samples.resize(N);
            auto rnd = make_rng(0x51EE1u);
            PinkNoise pink;
            constexpr f32 modes[6]  = {487.0f, 892.0f, 1340.0f, 2110.0f, 3190.0f, 4420.0f};
            constexpr f32 decays[6] = {18.0f,  26.0f,  34.0f,   48.0f,   68.0f,   95.0f};
            constexpr f32 amps[6]   = {0.22f,  0.19f,  0.15f,   0.11f,   0.07f,   0.04f};
            for (usize i = 0; i < N; ++i) {
                const f32 t = static_cast<f32>(i) / kSRf;
                const f32 att = std::min(t / 0.0008f, 1.0f);
                const f32 w = rnd();
                const f32 splat = (w * 0.65f + pink.next(w) * 1.4f) * std::exp(-t * 165.0f) * 0.72f;
                f32 body = 0.0f;
                for (int m = 0; m < 6; ++m) {
                    body += std::sin(2.0f * math::kPi * modes[m] * t + static_cast<f32>(m) * 1.3f) *
                            std::exp(-t * decays[m]) * amps[m];
                }
                c->mono_samples[i] = std::tanh((splat + body * att) * 1.15f) * 0.85f;
            }
            sfx_metal_hit_ = std::move(c);
        }

        // 2) Natural Stone / Masonry Bullet Impact (crisp crack + low stone thud + falling gravel chips!)
        {
            auto c = std::make_shared<audio::AudioClip>();
            c->sample_rate = kSR; c->channels = 1;
            const usize N = kSR * 24 / 100;
            c->mono_samples.resize(N, 0.0f);
            auto rnd = make_rng(0x5704Eu);
            PinkNoise pink;
            f32 lp = 0.0f;
            for (usize i = 0; i < N; ++i) {
                const f32 t = static_cast<f32>(i) / kSRf;
                const f32 w = rnd();
                const f32 p = pink.next(w);
                lp += 0.14f * (p - lp);
                const f32 thud  = lp * std::exp(-t * 38.0f) * 2.4f;
                const f32 crack = w * std::exp(-t * 210.0f) * 0.60f;
                const f32 grit  = p * std::exp(-t * 62.0f) * 0.95f;
                c->mono_samples[i] = thud + crack + grit;
            }
            // Add 4 tiny realistic falling stone chips (25ms..140ms)
            constexpr f32 chip_t[4] = {0.028f, 0.056f, 0.095f, 0.138f};
            constexpr f32 chip_a[4] = {0.22f,  0.16f,  0.11f,  0.07f};
            for (int k = 0; k < 4; ++k) {
                const usize s0 = static_cast<usize>(chip_t[k] * kSRf);
                for (usize j = 0; j < 700 && s0 + j < N; ++j) {
                    const f32 tj = static_cast<f32>(j) / kSRf;
                    c->mono_samples[s0 + j] += rnd() * std::exp(-tj * 280.0f) * chip_a[k];
                }
            }
            for (f32& s : c->mono_samples) s = std::tanh(s * 0.95f) * 0.85f;
            sfx_stone_hit_ = std::move(c);
        }

        // 3) Natural Water Bullet Splash (organic cavity bubble upward plop + filtered water spray!)
        {
            auto c = std::make_shared<audio::AudioClip>();
            c->sample_rate = kSR; c->channels = 1;
            const usize N = kSR * 34 / 100;
            c->mono_samples.resize(N, 0.0f);
            auto rnd = make_rng(0xA0A7E5u);
            PinkNoise pink;
            f32 bp1 = 0.0f, lp1 = 0.0f, ph = 0.0f;
            for (usize i = 0; i < N; ++i) {
                const f32 t = static_cast<f32>(i) / kSRf;
                // Bubble cavity plop rises in pitch as air pocket collapses (Minnaert bubble physics!)
                const f32 bf = 240.0f + 520.0f * (1.0f - std::exp(-t * 36.0f));
                ph += 2.0f * math::kPi * bf / kSRf;
                const f32 plop = std::sin(ph) * std::min(t / 0.004f, 1.0f) * std::exp(-t * 32.0f) * 0.42f;
                // Band-passed natural water splash burst (600Hz..3.2kHz)
                const f32 pn = pink.next(rnd());
                lp1 += 0.28f * (pn - lp1);
                bp1 += 0.06f * (lp1 - bp1);
                const f32 spray = (lp1 - bp1) * std::min(t / 0.008f, 1.0f) * std::exp(-t * 11.5f) * 3.6f;
                c->mono_samples[i] = std::tanh(plop + spray) * 0.78f;
            }
            sfx_water_hit_ = std::move(c);
        }

        // 4) Four Distinct Natural Stone-Tile Boot Footsteps (2-phase heel-strike + toe-roll + natural grit!)
        for (usize v = 0; v < sfx_footsteps_stone_.size(); ++v) {
            auto c = std::make_shared<audio::AudioClip>();
            c->sample_rate = kSR; c->channels = 1;
            const usize N = kSR * 13 / 100; // 130ms natural stride contact
            c->mono_samples.resize(N, 0.0f);
            auto rnd = make_rng(0xF00710u + static_cast<u32>(v) * 0x9E37u);
            PinkNoise pink;
            f32 lp_lo = 0.0f, lp_mid = 0.0f, hp_prev = 0.0f;
            const f32 toe_delay = 0.022f + static_cast<f32>(v) * 0.004f;
            const f32 stone_f = 155.0f + static_cast<f32>(v) * 22.0f;
            for (usize i = 0; i < N; ++i) {
                const f32 t = static_cast<f32>(i) / kSRf;
                const f32 w = rnd();
                const f32 p = pink.next(w);
                lp_lo  += 0.045f * (p - lp_lo);
                lp_mid += 0.22f * (p - lp_mid);
                const f32 grit = (lp_mid - hp_prev) * 0.65f;
                hp_prev = lp_mid;
                // Phase 1: solid leather/rubber heel contact on travertine stone
                const f32 e1 = std::min(t / 0.003f, 1.0f) * std::exp(-t * 58.0f);
                const f32 thump = std::sin(2.0f * math::kPi * stone_f * t) * std::exp(-t * 85.0f) * 0.14f;
                // Phase 2: gentle forefoot toe-roll & micro-grit scuff 22..34ms later
                const f32 t2 = std::max(0.0f, t - toe_delay);
                const f32 e2 = (t > toe_delay) ? (std::min(t2 / 0.006f, 1.0f) * std::exp(-t2 * 44.0f)) : 0.0f;
                const f32 sig = (lp_lo * 2.8f + grit * 0.85f) * e1 + thump + (lp_lo * 1.4f + grit * 1.35f) * e2 * 0.65f;
                c->mono_samples[i] = std::tanh(sig * 1.1f) * 0.72f;
            }
            sfx_footsteps_stone_[v] = std::move(c);
        }

        // 5) Three Distinct Natural Water-Wading Splash Footsteps (gentle swish + Minnaert water droplets!)
        for (usize v = 0; v < sfx_footsteps_water_.size(); ++v) {
            auto c = std::make_shared<audio::AudioClip>();
            c->sample_rate = kSR; c->channels = 1;
            const usize N = kSR * 26 / 100;
            c->mono_samples.resize(N, 0.0f);
            auto rnd = make_rng(0xAA0A01u + static_cast<u32>(v) * 0x7F4Au);
            PinkNoise pink;
            f32 lp = 0.0f, hp = 0.0f;
            for (usize i = 0; i < N; ++i) {
                const f32 t = static_cast<f32>(i) / kSRf;
                const f32 p = pink.next(rnd());
                lp += 0.26f * (p - lp);
                hp += 0.055f * (lp - hp);
                const f32 swish = (lp - hp) * std::min(t / 0.014f, 1.0f) * std::exp(-t * 14.0f) * 3.2f;
                c->mono_samples[i] = swish;
            }
            // Add 3 delicate water droplets per step
            for (int d = 0; d < 3; ++d) {
                const usize s0 = static_cast<usize>((0.015f + static_cast<f32>(d) * 0.042f + static_cast<f32>(v) * 0.008f) * kSRf);
                const f32 f0 = 360.0f + static_cast<f32>((v * 3 + d) * 115);
                f32 ph = 0.0f;
                for (usize j = 0; j < 1800 && s0 + j < N; ++j) {
                    const f32 tj = static_cast<f32>(j) / kSRf;
                    ph += 2.0f * math::kPi * (f0 + 420.0f * tj * 18.0f) / kSRf;
                    c->mono_samples[s0 + j] += std::sin(ph) * std::exp(-tj * 95.0f) * 0.14f;
                }
            }
            for (f32& s : c->mono_samples) s = std::tanh(s * 0.95f) * 0.70f;
            sfx_footsteps_water_[v] = std::move(c);
        }

        // 6) Seamless 6.0-Second TRUE STEREO Natural Swimming-Pool Water Lapping Ambience!
        // Calming, organic stereo water ripples + slow gentle lapping swells + subtle droplets (zero static hiss!)
        {
            auto c = std::make_shared<audio::AudioClip>();
            c->sample_rate = kSR; c->channels = 2;
            constexpr usize N = kSR * 6; // 6.0s seamless loop
            constexpr usize kXfade = kSR / 2; // 0.5s equal-power crossfade tail for 100% invisible looping!
            std::vector<f32> raw_l(N + kXfade, 0.0f), raw_r(N + kXfade, 0.0f);
            auto rnd_l = make_rng(0x7001A1u);
            auto rnd_r = make_rng(0x7001B2u);
            PinkNoise pink_l, pink_r;
            f32 lp_l1 = 0, lp_l2 = 0, hp_l = 0;
            f32 lp_r1 = 0, lp_r2 = 0, hp_r = 0;
            for (usize i = 0; i < N + kXfade; ++i) {
                const f32 t = static_cast<f32>(i) / kSRf;
                // Gentle organic pool wave swells (slowly breathing L/R independently like real pool ripples!)
                const f32 sw_l = 0.52f + 0.28f * std::sin(2.0f * math::kPi * (t / 6.0f) * 2.0f + 0.4f)
                                       + 0.20f * std::sin(2.0f * math::kPi * (t / 6.0f) * 5.0f + 1.1f);
                const f32 sw_r = 0.52f + 0.28f * std::sin(2.0f * math::kPi * (t / 6.0f) * 2.0f + 2.5f)
                                       + 0.20f * std::sin(2.0f * math::kPi * (t / 6.0f) * 3.0f + 0.2f);
                const f32 pl = pink_l.next(rnd_l());
                const f32 pr = pink_r.next(rnd_r());
                // Warm band-pass water texture (180Hz..1.8kHz — silky liquid, ZERO high-frequency TV static!)
                const f32 a_l = 0.08f + 0.07f * sw_l;
                const f32 a_r = 0.08f + 0.07f * sw_r;
                lp_l1 += a_l * (pl - lp_l1);
                lp_l2 += a_l * (lp_l1 - lp_l2);
                hp_l  += 0.015f * (lp_l2 - hp_l);
                lp_r1 += a_r * (pr - lp_r1);
                lp_r2 += a_r * (lp_r1 - lp_r2);
                hp_r  += 0.015f * (lp_r2 - hp_r);
                raw_l[i] = (lp_l2 - hp_l) * (1.25f + 0.65f * sw_l);
                raw_r[i] = (lp_r2 - hp_r) * (1.25f + 0.65f * sw_r);
            }
            // Sprinkle 18 delicate soft Minnaert ripple-edge droplets across the 6s stereo field
            auto drng = make_rng(0xD5091E7u);
            for (int d = 0; d < 18; ++d) {
                const f32 u0 = 0.5f + 0.5f * drng();
                const usize s0 = static_cast<usize>((0.25f + u0 * 5.2f) * kSRf);
                const f32 pan = 0.5f + 0.5f * drng();
                const f32 f0 = 420.0f + (0.5f + 0.5f * drng()) * 580.0f;
                const f32 amp = 0.035f + (0.5f + 0.5f * drng()) * 0.045f;
                f32 ph = 0.0f;
                for (usize j = 0; j < 2200 && s0 + j < N + kXfade; ++j) {
                    const f32 tj = static_cast<f32>(j) / kSRf;
                    ph += 2.0f * math::kPi * (f0 + 520.0f * tj * 16.0f) / kSRf;
                    const f32 dv = std::sin(ph) * std::min(tj / 0.002f, 1.0f) * std::exp(-tj * 85.0f) * amp;
                    raw_l[s0 + j] += dv * std::sqrt(1.0f - pan);
                    raw_r[s0 + j] += dv * std::sqrt(pan);
                }
            }
            // Equal-power loop wrap crossfade (zero seam click!)
            c->stereo_samples.resize(N * 2u);
            for (usize i = 0; i < N; ++i) {
                f32 l = raw_l[i];
                f32 r = raw_r[i];
                if (i < kXfade) {
                    const f32 u = static_cast<f32>(i) / static_cast<f32>(kXfade);
                    const f32 w_in  = std::sin(u * math::kPi * 0.5f);
                    const f32 w_out = std::cos(u * math::kPi * 0.5f);
                    l = raw_l[i] * w_in + raw_l[N + i] * w_out;
                    r = raw_r[i] * w_in + raw_r[N + i] * w_out;
                }
                c->stereo_samples[i * 2u]      = std::clamp(l, -0.8f, 0.8f);
                c->stereo_samples[i * 2u + 1u] = std::clamp(r, -0.8f, 0.8f);
            }
            sfx_water_ambient_ = std::move(c);
        }
    }

    [[nodiscard]] bool is_point_in_water(const Vec3& p, f32 y_margin = 0.55f) const noexcept {
        for (const auto& e : entities) {
            if (!e.visible || e.kind != EntityKind::Water) continue;
            const Vec3 c = e.world_center();
            const f32 hx = std::max(e.half_extents.x * e.scale.x, 0.25f);
            const f32 hz = std::max(e.half_extents.z * e.scale.z, 0.25f);
            if (std::abs(p.x - c.x) <= hx && std::abs(p.z - c.z) <= hz && std::abs(p.y - c.y) <= y_margin) {
                return true;
            }
        }
        return false;
    }

    void play_weapon_fire(const Vec3& muzzle_pos, f32 /*pitch_var*/ = 1.0f, f32 gain_var = 1.0f) {
        if (!sfx_enabled_) return;
        ensure_weapon_audio_loaded();
        if (!ak_fire_clip_) return;
        // Up to 8 overlapping natural shot tails; 100% native pitch = 1.0f & zero comb-reverb (no robotic phasing!)
        const u32 slot = ak_fire_slot_++ % static_cast<u32>(ak_fire_voices_.size());
        if (ak_fire_voices_[slot].valid()) {
            (void)audio_world_.stop(ak_fire_voices_[slot]);
        }
        audio::AudioSource src{};
        src.position = muzzle_pos;
        src.gain = 0.92f * std::clamp(gain_var, 0.95f, 1.04f);
        src.pitch = 1.0f;         // bit-pure 48kHz native playback -> ZERO pitched/robotic artifacts!
        src.spatial_blend = 0.0f; // 100% pure studio TRUE STEREO straight to WASAPI Float32!
        src.reverb_send = 0.0f;   // ZERO metallic comb-filter reverb!
        ak_fire_voices_[slot] = audio_world_.play(ak_fire_clip_, src);
    }

    void play_weapon_reload(const Vec3& pos) {
        if (!sfx_enabled_) return;
        ensure_weapon_audio_loaded();
        if (!ak_reload_clip_) return;
        if (ak_reload_voice_.valid()) (void)audio_world_.stop(ak_reload_voice_);
        audio::AudioSource src{};
        src.position = pos;
        src.gain = 0.92f;
        src.pitch = 1.0f;
        src.spatial_blend = 0.0f;
        src.reverb_send = 0.0f;
        ak_reload_voice_ = audio_world_.play(ak_reload_clip_, src);
    }

    void play_bullet_impact(const Vec3& pos, bool is_metal, f32 pitch_var = 1.0f, bool is_water = false) {
        if (!sfx_enabled_) return;
        ensure_weapon_audio_loaded();
        const bool water_hit = is_water || is_point_in_water(pos, 0.35f);
        auto clip = water_hit ? sfx_water_hit_ : (is_metal ? sfx_metal_hit_ : sfx_stone_hit_);
        if (!clip) return;
        audio::AudioSource src{};
        src.position = pos;
        src.gain = water_hit ? 0.58f : (is_metal ? 0.46f : 0.38f);
        src.pitch = std::clamp(pitch_var, 0.92f, 1.08f);
        src.spatial_blend = 1.0f;
        src.reverb_send = 0.0f;
        src.air_absorption = 0.75f;
        src.reference_distance = 5.0f;
        src.max_distance = 80.0f;
        src.rolloff = 0.95f;
        (void)audio_world_.play(clip, src);
    }

    void play_footstep(const Vec3& pos, bool sprinting, f32 pitch_var = 1.0f) {
        if (!sfx_enabled_) return;
        ensure_weapon_audio_loaded();
        const bool in_water = is_point_in_water(pos, 0.85f);
        std::shared_ptr<audio::AudioClip> clip;
        if (in_water) {
            clip = sfx_footsteps_water_[footstep_idx_++ % sfx_footsteps_water_.size()];
        } else {
            clip = sfx_footsteps_stone_[footstep_idx_++ % sfx_footsteps_stone_.size()];
        }
        if (!clip) return;
        audio::AudioSource src{};
        src.position = pos;
        src.gain = in_water ? (sprinting ? 0.42f : 0.28f) : (sprinting ? 0.30f : 0.20f);
        src.pitch = std::clamp(pitch_var, 0.95f, 1.05f);
        src.spatial_blend = 0.12f;
        src.reverb_send = 0.0f;
        (void)audio_world_.play(clip, src);
    }

    // Crisp AAA tactical UI audio feedback (0=Hover tick, 1=Click confirm, 2=Toggle switch, 3=Back/Close)
    void play_ui_sfx(int kind) {
        if (!sfx_enabled_) return;
        static std::array<std::shared_ptr<audio::AudioClip>, 4> ui_clips;
        static bool ui_clips_init = false;
        if (!ui_clips_init) {
            ui_clips_init = true;
            constexpr u32 kSR = 48000u;
            constexpr f32 kSRf = static_cast<f32>(kSR);
            auto synth = [&](f32 dur_s, f32 f0, f32 f1, f32 decay, f32 amp) {
                auto c = std::make_shared<audio::AudioClip>();
                c->sample_rate = kSR;
                c->channels = 1u;
                const usize n = static_cast<usize>(dur_s * kSRf);
                c->mono_samples.resize(n);
                f32 ph = 0.0f;
                for (usize i = 0; i < n; ++i) {
                    const f32 t = static_cast<f32>(i) / kSRf;
                    const f32 frac = static_cast<f32>(i) / static_cast<f32>(std::max<usize>(n, 1));
                    const f32 freq = f0 + (f1 - f0) * frac;
                    ph += 2.0f * math::kPi * freq / kSRf;
                    const f32 attack = std::min(1.0f, t / 0.0025f);
                    const f32 env = attack * std::exp(-t * decay);
                    const f32 s = std::sin(ph) * 0.72f + std::sin(ph * 2.03f) * 0.28f;
                    c->mono_samples[i] = s * env * amp;
                }
                return c;
            };
            ui_clips[0] = synth(0.032f, 1650.0f, 1280.0f, 130.0f, 0.14f); // Hover: feather-light tactical tick
            ui_clips[1] = synth(0.068f,  980.0f, 1420.0f,  52.0f, 0.24f); // Click: crisp rising confirmation
            ui_clips[2] = synth(0.052f, 1240.0f, 1680.0f,  75.0f, 0.20f); // Toggle: tactile switch snap
            ui_clips[3] = synth(0.062f,  780.0f,  460.0f,  58.0f, 0.22f); // Back: soft muted descent
        }
        const int idx = std::clamp(kind, 0, 3);
        if (!ui_clips[static_cast<usize>(idx)]) return;
        audio::AudioSource src{};
        src.gain = 0.85f;
        src.pitch = 1.0f;
        src.spatial_blend = 0.0f;
        src.reverb_send = 0.0f;
        src.bus = audio::AudioBus::Ui;
        (void)audio_world_.play(ui_clips[static_cast<usize>(idx)], src);
    }

    // ---- "Horizon" default look: golden-hour sky over a dark, mirror-glossy floor with the glowing editor grid.
    renderer::MaterialId mat_horizon_floor_{}, mat_horizon_chrome_{}, mat_horizon_steel_{};
    renderer::MaterialId mat_dual_concrete_{}, mat_dual_clay_{};

    // ---- World grid material (shader MAT_WORLD_GRID = 18): world-aligned prototype grid on any poly shape.
    // Procedural materials read the id from the vertex colour alpha, so the entity uses MaterialId{} and its
    // poly slot colour carries 18 (kept across every edit / resync).
    static constexpr f32 kWorldGridMatId = 18.0f;
    static constexpr f32 kWorldGroundMatId = 19.0f; // NOVA default ground (concrete slabs, 4 m joints)
    static constexpr f32 kWorldGroundWetMatId = 20.0f; // wet runway: dark damp concrete, mirror puddles, taxi line
    void apply_world_material(renderer::WorldRenderer& world, CraftEntity& e, f32 mat_id) {
        if (!e.poly_mesh.has_value()) return;
        e.material = renderer::MaterialId{};
        e.poly_slot_colors.assign(1, Vec4{1.0f, 1.0f, 1.0f, mat_id});
        e.poly_slot_meshes.clear();
        e.poly_slot_materials.clear();
        sync_poly_mesh_to_gpu(e, world);
    }
    // Floor style of the default "Floor" entity: true = NOVA concrete ground, false = prototype grid.
    [[nodiscard]] int find_default_floor() const noexcept {
        for (usize i = 0; i < entities.size(); ++i) {
            const CraftEntity& e = entities[i];
            if (e.poly_mesh.has_value() && e.poly_slot_colors.size() == 1 && e.name.rfind("Floor", 0) == 0) {
                const f32 a = e.poly_slot_colors[0].w;
                if (std::abs(a - kWorldGridMatId) < 0.1f || std::abs(a - kWorldGroundMatId) < 0.1f ||
                    std::abs(a - kWorldGroundWetMatId) < 0.1f) return static_cast<int>(i);
            }
        }
        return -1;
    }
    // 0 = prototype grid, 1 = concrete, 2 = wet runway, -1 = no default floor
    [[nodiscard]] int floor_style() const noexcept {
        const int f = find_default_floor();
        if (f < 0) return -1;
        const f32 a = entities[static_cast<usize>(f)].poly_slot_colors[0].w;
        if (std::abs(a - kWorldGroundWetMatId) < 0.1f) return 2;
        if (std::abs(a - kWorldGroundMatId) < 0.1f) return 1;
        return 0;
    }
    [[nodiscard]] bool floor_is_concrete() const noexcept { return floor_style() >= 1; }
    // Fallback PBR materials for procedural world-shader meshes (e.g. default Floor with MaterialId{})
    // when rendered inside the Secondary Dual-3D LookDev Viewport (prevents blinding white default albedo!).
    [[nodiscard]] renderer::MaterialId dual_preview_floor_mat(renderer::WorldRenderer& world) {
        const int fs = floor_style();
        if (fs == 1) {
            if (!mat_dual_concrete_.valid()) {
                renderer::PbrMaterial m{};
                m.base_color_factor = {0.095f, 0.100f, 0.112f, 1.0f};
                m.metallic = 0.02f;
                m.roughness = 0.58f;
                mat_dual_concrete_ = world.add_material(m);
            }
            return mat_dual_concrete_;
        }
        if (!mat_horizon_floor_.valid()) {
            renderer::PbrMaterial fl{};
            fl.base_color_factor = {0.038f, 0.044f, 0.056f, 1.0f};
            fl.metallic = 0.04f;
            fl.roughness = 0.24f;
            mat_horizon_floor_ = world.add_material(fl);
        }
        return mat_horizon_floor_;
    }
    [[nodiscard]] renderer::MaterialId dual_preview_clay_mat(renderer::WorldRenderer& world) {
        if (!mat_dual_clay_.valid()) {
            renderer::PbrMaterial m{};
            m.base_color_factor = {0.26f, 0.28f, 0.32f, 1.0f};
            m.metallic = 0.04f;
            m.roughness = 0.52f;
            mat_dual_clay_ = world.add_material(m);
        }
        return mat_dual_clay_;
    }
    // Cycles Concrete -> Wet Runway -> Grid -> Concrete, or sets a style directly (style >= 0).
    void toggle_floor_style(renderer::WorldRenderer& world, int style = -1) {
        const int f = find_default_floor();
        if (f < 0) { toast("No default floor in this scene"); return; }
        push_undo("Floor Style");
        const int cur = floor_style();
        const int next = style >= 0 ? style : (cur == 1 ? 2 : (cur == 2 ? 0 : 1));
        {   // older scenes: one giant quad -> tessellate (km-sized triangles flicker with false RT self-shadows)
            CraftEntity& fe = entities[static_cast<usize>(f)];
            if (fe.poly_mesh->faces.size() == 1u && fe.poly_mesh->vertices.size() == 4u) {
                Vec3 bmin{1e30f, 1e30f, 1e30f}, bmax{-1e30f, -1e30f, -1e30f};
                for (const auto& v : fe.poly_mesh->vertices) {
                    bmin = {std::min(bmin.x, v.x), std::min(bmin.y, v.y), std::min(bmin.z, v.z)};
                    bmax = {std::max(bmax.x, v.x), std::max(bmax.y, v.y), std::max(bmax.z, v.z)};
                }
                const f32 sx = bmax.x - bmin.x, sz = bmax.z - bmin.z;
                if (std::max(sx, sz) > 100.0f && bmax.y - bmin.y < 1e-3f) {
                    fe.poly_mesh = renderer::PolyMesh::make_plane_grid(sx, sz,
                        static_cast<u32>(std::clamp(sx / 50.0f, 1.0f, 64.0f)), static_cast<u32>(std::clamp(sz / 50.0f, 1.0f, 64.0f)));
                    const Vec3 c{(bmin.x + bmax.x) * 0.5f, bmin.y, (bmin.z + bmax.z) * 0.5f};
                    for (auto& v : fe.poly_mesh->vertices) v = v + c;
                    fe.poly_mesh->compute_bounds(fe.local_center, fe.half_extents);
                }
            }
        }
        apply_world_material(world, entities[static_cast<usize>(f)],
                             next == 1 ? kWorldGroundMatId : (next == 2 ? kWorldGroundWetMatId : kWorldGridMatId));
        if (style < 0) toast(next == 1 ? "Floor: NOVA Concrete" : (next == 2 ? "Floor: Wet Runway" : "Floor: Prototype Grid"));
    }
    void apply_world_grid(renderer::WorldRenderer& world, CraftEntity& e) {
        if (!e.poly_mesh.has_value()) return;
        e.material = renderer::MaterialId{};
        e.poly_slot_colors.assign(1, Vec4{1.0f, 1.0f, 1.0f, kWorldGridMatId});
        e.poly_slot_meshes.clear();
        e.poly_slot_materials.clear();
        sync_poly_mesh_to_gpu(e, world);
    }
    void apply_horizon_look(renderer::WorldRenderer& world, bool add_props) {
        if (!mat_horizon_floor_.valid()) {
            renderer::PbrMaterial fl{};
            fl.base_color_factor = {0.030f, 0.034f, 0.042f, 1.0f}; // near-black blue slate
            fl.metallic = 0.0f;
            fl.roughness = 0.14f;                                   // glossy: mirrors the sunset and the props
            mat_horizon_floor_ = world.add_material(fl);
            renderer::PbrMaterial ch{};
            ch.base_color_factor = {0.96f, 0.96f, 0.97f, 1.0f};
            ch.metallic = 1.0f;
            ch.roughness = 0.05f;
            mat_horizon_chrome_ = world.add_material(ch);
            renderer::PbrMaterial st{};
            st.base_color_factor = {0.78f, 0.74f, 0.70f, 1.0f};
            st.metallic = 1.0f;
            st.roughness = 0.32f;
            mat_horizon_steel_ = world.add_material(st);
        }
        apply_sky_preset(2);   // Sunset: sun on the horizon lights the clouds
        sky.sun_hour = 18.35f; // a little above the horizon -> long golden reflections on the floor
        sky.bloom = std::max(sky.bloom, 0.10f);
        const int fl = spawn_editable_poly(world, "Floor", renderer::PolyMesh::make_plane_grid(2000.0f, 2000.0f, 40u, 40u), {0.0f, 0.0f, 0.0f}, true);
        if (fl >= 0) {
            entities[static_cast<usize>(fl)].name = "Floor";
            // NOVA identity: new scenes stand on a real concrete apron (4 m slab joints = measuring grid).
            // View > Filter > "Floor: Concrete / Grid" switches back to the prototype grid.
            apply_world_material(world, entities[static_cast<usize>(fl)], kWorldGroundMatId);
        }
        if (add_props) {
            (void)spawn_editable_poly(world, "Cube", renderer::PolyMesh::make_box(1.2f, 1.2f, 1.2f), {3.0f, 0.6f, -4.0f}, true);
            renderer::PolyMesh sph = renderer::PolyMesh::from_mesh_data(benchmark::make_hero_sphere(0.6f, 32, 20), 1e-3f);
            sph.smooth_shading = true;
            const int sp = spawn_editable_poly(world, "Sphere", std::move(sph), {4.6f, 0.6f, -4.0f});
            if (sp >= 0) entities[static_cast<usize>(sp)].material = mat_horizon_chrome_;
            renderer::PolyMesh cyl = renderer::PolyMesh::make_cylinder(32, 0.5f, 1.2f);
            cyl.smooth_shading = true;
            (void)spawn_editable_poly(world, "Cylinder", std::move(cyl), {6.2f, 0.6f, -4.0f}, true);
        }
        selected = -1;
        multi_selected_.clear();
        world.invalidate_shadows();
        world.invalidate_contact_ao();
    }

    // Create a clean New Scene — optionally pre-seeded with Sky + Point Light + Plane + Terrain!
    void create_new_scene(renderer::WorldRenderer& world, bool populate_starter = true) {
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = true;
        clay_scene = false;
        inspect_sky = false;
        entities.clear();
        clear_all_cloth_slots(world);
        clear_undo_history();
        selected = -1;
        // Studio-calibrated natural daylight-golden balance: vivid authentic PBR colors (olive cloth, flags, skin, metal!)
        apply_sky_preset(0);
        sky.sun_hour = 15.65f;
        sky.sun_intensity = 4.10f;
        sky.sun_color = {1.0f, 0.90f, 0.78f};
        sky.sky_zenith = {0.15f, 0.35f, 0.76f};
        sky.sky_horizon = {0.58f, 0.72f, 0.90f};
        sky.ground_color = {0.36f, 0.31f, 0.25f};
        sky.ambient = 0.60f;
        sky.fog_density = 0.00008f;
        sky.exposure = 0.76f;
        sky.bloom = 0.12f;
        sky.saturation = 1.03f;
        sky.sky_gain = 1.20f;
        // Default look of every new scene: golden-hour horizon, dark glossy floor, glowing editor grid.
        apply_horizon_look(world, populate_starter);
        if (populate_starter) {
            toast("New Scene: Horizon studio (sunset sky, glossy floor, grid)");
        } else {
            inspect_sky = true;
            toast("Empty New Scene: Horizon studio - add objects with Shift+A");
        }
        if ((false)) {
            // legacy starter (kept for reference): 1. Sculpted 3D Procedural Mountain Terrain (with flat playable central clearing)
            spawn_terrain(world, {0.0f, -0.35f, -10.0f}, 18.0f, 0.032f, 42.0f, true);
            // 2. Clean 3D PBR Ground Plane sitting cleanly ON TOP of the sunlit valley floor!
            const f32 valley_y = ground_height_at(0.0f, 0.0f);
            const int pl_idx = spawn_plane(world, {0.0f, valley_y + 0.14f, 0.0f});
            entities[static_cast<usize>(pl_idx)].material = mats_.dirt_road;
            entities[static_cast<usize>(pl_idx)].uv_tile = {1.2f, 1.2f};
            // 3. Draggable Glowing 3D Point Light (balanced warm studio rim light)
            const int lt_idx = spawn_point_light(world, {2.8f, valley_y + 2.4f, -1.5f});
            entities[static_cast<usize>(lt_idx)].light->color = {1.0f, 0.82f, 0.58f};
            entities[static_cast<usize>(lt_idx)].light->intensity = 10.0f;
            entities[static_cast<usize>(lt_idx)].light->range = 16.0f;
            // Select the Point Light so its 3D Move Gizmo + Light controls are immediately live!
            selected = lt_idx;
            toast("New Scene Ready: Studio Sky + Light + Plane + Terrain!");
        } else if ((false)) {
            inspect_sky = true;
            toast("Empty New Scene Ready — click +PLANE / +TERRAIN / +LIGHT!");
        }
        requested_cam_pos = {0.0f, 2.4f, 8.5f};
        requested_cam_yaw = math::radians(-90.0f);
        requested_cam_pitch = math::radians(-9.0f);
        camera_reset_requested = true;
        world.invalidate_contact_ao();
    }

    // Load the Architectural Clay GI Lighting Benchmark Courtyard (pure beveled clay + warm-peach / cool-cobalt GI!)
    void load_clay_gi_scene(renderer::WorldRenderer& world) {
        megalights_showcase_ = false;
        mega_lights_.clear();
        mega_fixtures_.clear();
        blank_scene = true;
        clay_scene = true;
        inspect_sky = false;
        entities.clear();
        clear_all_cloth_slots(world);
        clear_undo_history();
        selected = -1;
        if (clay_part_meshes_.empty()) {
            const clay::ClayScene cs = clay::build_clay_scene();
            clay_colliders_ = cs.colliders;
            clay_parts_meta_ = cs.parts;
            clay_part_meshes_.reserve(cs.parts.size());
            for (const auto& pt : cs.parts) {
                clay_part_meshes_.push_back(world.upload(pt.mesh));
            }
        }
        for (usize i = 0; i < clay_parts_meta_.size(); ++i) {
            const auto& pt = clay_parts_meta_[i];
            CraftEntity e;
            e.name = pt.name;
            e.kind = EntityKind::Mesh;
            e.mesh = clay_part_meshes_[i];
            e.material = {}; // procedural Clay/Water material in world.slang
            e.local_center = pt.center;
            e.half_extents = pt.half_extents;
            e.two_sided = pt.two_sided;
            e.casts_shadow = pt.casts_shadow;
            e.has_collider = pt.has_collider;
            e.is_static_village = true;
            e.visible = true;
            entities.push_back(std::move(e));
        }
        if (entities.size() > 4) {
            selected = 4; // Pre-select Clay_Left_Brick_Wall so user can press [H] or [C] immediately!
        }
        // Pure Physical Golden-Hour Palette: rich golden-apricot key sun (saturated terracotta-peach diffuse
        // + luminous butter-cream bevel specular) vs vivid royal-cerulean sky fill (crisp cool slate shadows!).
        sky.preset_id = 0;
        sky.sky_gain = 4.5f;   // FIXED: benchmark must not inherit sky_gain
        sky.sun_hour = 17.35f;
        sky.sun_intensity = 4.05f;
        sky.sun_color = {1.00f, 0.43f, 0.11f};
        sky.sky_zenith = {0.018f, 0.200f, 0.78f};
        sky.sky_horizon = {0.20f, 0.55f, 0.94f};
        sky.ground_color = {0.64f, 0.44f, 0.25f};
        sky.ambient = 0.52f;
        sky.fog_density = 0.00008f;
        sky.exposure = 0.66f;
        sky.bloom = 0.14f;
        sky.saturation = 1.20f;

        requested_cam_pos = {0.14f, 1.48f, 9.85f};
        requested_cam_yaw = math::radians(-91.2f);
        requested_cam_pitch = math::radians(-0.6f);
        camera_reset_requested = true;
        world.invalidate_contact_ao();
        world.invalidate_shadows();
        toast("Loaded Clay GI Lighting Benchmark (F1 Hide UI | F5 Play)");
    }

    void push_clay_layers(std::vector<renderer::WorldDrawItem>& /*out*/) const {
        // Clay parts are now individual selectable/hideable CraftEntities in `entities`!
    }

    [[nodiscard]] const std::vector<village::Collider>& clay_colliders() const noexcept { return clay_colliders_; }

    // Ground height query for Play Mode walking & Editor drag-and-drop snapping!
    [[nodiscard]] f32 ground_height_at(f32 x, f32 z) const noexcept {
        if (clay_scene) {
            return clay::detail::ground_height(x, z);
        }
        if (!blank_scene) {
            return village::terrain_height(x, z);
        }
        bool hit = false;
        f32 best_y = -1e6f;
        for (const auto& e : entities) {
            if (!e.visible) continue;
            if (e.kind == EntityKind::Plane && e.has_collider) {
                const f32 hx = e.half_extents.x * std::abs(e.scale.x);
                const f32 hz = e.half_extents.z * std::abs(e.scale.z);
                if (std::abs(x - e.position.x) <= hx && std::abs(z - e.position.z) <= hz) {
                    best_y = std::max(best_y, e.position.y);
                    hit = true;
                }
            } else if (e.kind == EntityKind::Terrain) {
                const f32 lx = (x - e.position.x) / std::max(e.scale.x, 0.05f);
                const f32 lz = (z - e.position.z) / std::max(e.scale.z, 0.05f);
                const f32 half = e.terrain->size * 0.5f;
                if (std::abs(lx) <= half && std::abs(lz) <= half) {
                    f32 local_h = 0.0f;
                    const auto tr_it = terrain_runtimes_.find(e.guid);
                    if (tr_it != terrain_runtimes_.end() && !tr_it->second.hf.empty()) {
                        local_h = tr_it->second.hf.sample_height(lx, lz);
                    } else {
                        local_h = craft_terrain_height(lx, lz, e.terrain->amp, e.terrain->freq, e.terrain->seed);
                    }
                    const f32 ty = e.position.y + local_h * e.scale.y;
                    best_y = std::max(best_y, ty);
                    hit = true;
                }
            }
        }
        return hit ? best_y : 0.0f;
    }

    // =========================================================================
    // NOVA CHRONO-SCRUBBER: 128-Step Named Random-Access History + Temporal Glide
    // =========================================================================
    void ensure_entity_guids() noexcept {
        for (auto& e : entities) {
            if (e.guid == 0u) {
                e.guid = next_entity_guid_++;
            } else if (e.guid >= next_entity_guid_) {
                next_entity_guid_ = e.guid + 1u;
            }
        }
    }


    static bool chrono_vec3_diff(const Vec3& a, const Vec3& b) noexcept {
        return std::abs(a.x - b.x) > 1e-4f || std::abs(a.y - b.y) > 1e-4f || std::abs(a.z - b.z) > 1e-4f;
    }

    static bool chrono_state_changed(const ChronoCapture& before,
                                     const std::vector<CraftEntity>& cur_ents,
                                     const SkyConfig& cur_sky) noexcept {
        if (before.entities.size() != cur_ents.size()) return true;
        for (usize i = 0; i < cur_ents.size(); ++i) {
            const auto& a = before.entities[i];
            const auto& b = cur_ents[i];
            if (a.guid != b.guid || a.parent_guid != b.parent_guid || a.visible != b.visible || a.locked != b.locked ||
                a.material.id != b.material.id || a.mesh.id != b.mesh.id || a.vgeo.id != b.vgeo.id ||
                a.vgeo_slice_mask != b.vgeo_slice_mask || a.vgeo_collision_mask != b.vgeo_collision_mask ||
                a.has_collider != b.has_collider ||
                a.casts_shadow != b.casts_shadow || a.two_sided != b.two_sided ||
                a.kind != b.kind || a.name != b.name ||
                gameplay_fields_differ(a, b) ||
                chrono_vec3_diff(a.position, b.position) ||
                chrono_vec3_diff(a.rotation_deg, b.rotation_deg) ||
                chrono_vec3_diff(a.scale, b.scale) ||
                chrono_vec3_diff(a.light->color, b.light->color) ||
                std::abs(a.light->intensity - b.light->intensity) > 1e-4f ||
                std::abs(a.light->range - b.light->range) > 1e-4f ||
                std::abs(a.uv_tile.x - b.uv_tile.x) > 1e-4f ||
                std::abs(a.uv_tile.y - b.uv_tile.y) > 1e-4f ||
                std::abs(a.uv_offset.x - b.uv_offset.x) > 1e-4f ||
                std::abs(a.uv_offset.y - b.uv_offset.y) > 1e-4f ||
                std::abs(a.uv_rotation_deg - b.uv_rotation_deg) > 1e-4f ||
                std::abs(a.pom_depth - b.pom_depth) > 1e-4f ||
                a.poly_mesh.has_value() != b.poly_mesh.has_value()) {
                return true;
            }
            if (a.poly_mesh.has_value() && b.poly_mesh.has_value()) {
                if (a.poly_mesh->vertices.size() != b.poly_mesh->vertices.size() ||
                    a.poly_mesh->faces.size() != b.poly_mesh->faces.size()) {
                    return true;
                }
            }
        }
        const auto& sa = before.sky;
        const auto& sb = cur_sky;
        if (sa.preset_id != sb.preset_id || sa.tonemap_mode != sb.tonemap_mode ||
            std::abs(sa.sun_hour - sb.sun_hour) > 1e-3f ||
            std::abs(sa.sun_azimuth - sb.sun_azimuth) > 1e-3f ||
            std::abs(sa.sun_tilt - sb.sun_tilt) > 1e-3f ||
            std::abs(sa.sun_intensity - sb.sun_intensity) > 1e-3f ||
            std::abs(sa.ambient - sb.ambient) > 1e-3f ||
            std::abs(sa.exposure - sb.exposure) > 1e-3f ||
            std::abs(sa.fog_density - sb.fog_density) > 1e-5f ||
            std::abs(sa.cloud_coverage - sb.cloud_coverage) > 1e-3f ||
            std::abs(sa.saturation - sb.saturation) > 1e-3f ||
            std::abs(sa.contrast - sb.contrast) > 1e-3f) {
            return true;
        }
        return false;
    }

    void clear_undo_history() {
        undo_pending_ = false;
        chrono_nodes_.clear();
        chrono_cursor_ = 0;
        commands_.clear();
        chrono_glide_.clear();
        chrono_scrubbing_ = false;
        chrono_hud_timer_ = 0.0f;
        last_coalesce_tag_ = 0;
    }

    [[nodiscard]] bool can_undo() const noexcept {
        return undo_pending_ || (!chrono_nodes_.empty() && chrono_cursor_ > 0);
    }

    [[nodiscard]] bool can_redo() const noexcept {
        return !undo_pending_ && !chrono_nodes_.empty() && (chrono_cursor_ + 1 < chrono_nodes_.size());
    }

    void clamp_selection_after_history() {
        if (selected >= static_cast<int>(entities.size())) {
            selected = static_cast<int>(entities.size()) - 1;
        }
        std::erase_if(multi_selected_, [&](int idx) {
            return idx < 0 || idx >= static_cast<int>(entities.size());
        });
    }

    void flush_undo() {
        if (!undo_pending_) return;
        undo_pending_ = false;
        last_coalesce_tag_ = 0;
        ensure_entity_guids();
        // Zero-no-op guard: if nothing actually changed (e.g. clicking a gizmo arrow without moving), skip!
        if (!chrono_state_changed(pending_before_, entities, sky)) {
            return;
        }
        if (chrono_nodes_.empty()) {
            ChronoNode base;
            base.label = "Initial State";
            base.selected = pending_before_.selected;
            base.multi_selected = pending_before_.multi_selected;
            chrono_nodes_.push_back(std::move(base));
            chrono_cursor_ = 0;
        } else if (chrono_cursor_ + 1 < chrono_nodes_.size()) {
            chrono_nodes_.resize(chrono_cursor_ + 1);
        }
        ChronoNode next_node = make_chrono_step(pending_before_, entities, sky);
        next_node.label = pending_undo_label_.empty() ? "Scene Edit" : pending_undo_label_;
        next_node.selected = selected;
        next_node.multi_selected = multi_selected_;
        pending_before_.entities.clear();
        pending_before_.entities.shrink_to_fit();
        chrono_nodes_.push_back(std::move(next_node));
        while (chrono_nodes_.size() > kChronoMaxNodes) {
            chrono_nodes_.erase(chrono_nodes_.begin());
            // The oldest node is the new baseline: its step is never applied again.
            ChronoNode& base = chrono_nodes_.front();
            base.changes.clear();
            base.order_before.clear();
            base.order_after.clear();
            base.sky_before.reset();
            base.sky_after.reset();
        }
        chrono_cursor_ = chrono_nodes_.size() - 1;
    }

    // The step from `before` to the current state: only the entities whose value changed (by GUID), the
    // entity order if it changed, and the sky. Undo memory now grows with what an edit touched, not with the
    // size of the scene.
    static ChronoNode make_chrono_step(const ChronoCapture& before, const std::vector<CraftEntity>& now,
                                       const SkyConfig& now_sky) {
        ChronoNode step;
        std::unordered_map<u64, usize> before_at;
        before_at.reserve(before.entities.size());
        for (usize i = 0; i < before.entities.size(); ++i) before_at.emplace(before.entities[i].guid, i);
        std::unordered_set<u64> still_present;
        still_present.reserve(now.size());
        for (const CraftEntity& e : now) {
            still_present.insert(e.guid);
            const auto it = before_at.find(e.guid);
            if (it == before_at.end()) {
                ChronoEntityChange c{e.guid, std::nullopt, e};
                trim_entity_components(*c.after);
                step.changes.push_back(std::move(c));
            } else if (!(before.entities[it->second] == e)) {
                ChronoEntityChange c{e.guid, before.entities[it->second], e};
                trim_entity_components(*c.after);
                step.changes.push_back(std::move(c));
            }
        }
        for (const CraftEntity& b : before.entities) {
            if (!still_present.contains(b.guid)) step.changes.push_back(ChronoEntityChange{b.guid, b, std::nullopt});
        }
        bool same_order = before.entities.size() == now.size();
        for (usize i = 0; same_order && i < now.size(); ++i) same_order = before.entities[i].guid == now[i].guid;
        if (!same_order) {
            step.order_before.reserve(before.entities.size());
            for (const CraftEntity& b : before.entities) step.order_before.push_back(b.guid);
            step.order_after.reserve(now.size());
            for (const CraftEntity& e : now) step.order_after.push_back(e.guid);
        }
        step.sky_before = before.sky;
        step.sky_after = now_sky;
        return step;
    }

    // Applies one history step to the live scene: forward (redo) writes `after`, backward (undo) writes `before`.
    // Entities the step did not touch keep their live state.
    void apply_chrono_step(const ChronoNode& step, bool forward) {
        std::unordered_map<u64, usize> at;
        at.reserve(entities.size());
        for (usize i = 0; i < entities.size(); ++i) at.emplace(entities[i].guid, i);
        std::unordered_set<u64> removed;
        for (const ChronoEntityChange& c : step.changes) {
            const std::optional<CraftEntity>& target = forward ? c.after : c.before;
            const auto it = at.find(c.guid);
            if (target) {
                if (it != at.end()) {
                    entities[it->second] = *target;
                } else {
                    entities.push_back(*target);
                }
            } else if (it != at.end()) {
                removed.insert(c.guid);
            }
        }
        if (!removed.empty()) {
            std::erase_if(entities, [&](const CraftEntity& e) { return removed.contains(e.guid); });
        }
        const std::vector<u64>& order = forward ? step.order_after : step.order_before;
        if (!order.empty()) {
            std::unordered_map<u64, usize> rank;
            rank.reserve(order.size());
            for (usize i = 0; i < order.size(); ++i) rank.emplace(order[i], i);
            std::stable_sort(entities.begin(), entities.end(), [&](const CraftEntity& a, const CraftEntity& b) {
                const auto ra = rank.find(a.guid);
                const auto rb = rank.find(b.guid);
                const usize ia = ra == rank.end() ? order.size() : ra->second;
                const usize ib = rb == rank.end() ? order.size() : rb->second;
                return ia < ib;
            });
        }
        const std::optional<SkyConfig>& s = forward ? step.sky_after : step.sky_before;
        if (s) sky = *s;
    }

    void push_undo(std::string_view label = "Scene Edit") {
        // Play edits are thrown away on Stop, so they must never become editor history.
        if (!editor_mode) return;
        if (!loading_scene_) scene_dirty = true;
        flush_undo();
        ++undo_push_serial_;
        ensure_entity_guids();
        pending_before_.label = "Initial State";
        pending_before_.entities = entities;
        trim_components_of(pending_before_.entities);
        pending_before_.sky = sky;
        pending_before_.selected = selected;
        pending_before_.multi_selected = multi_selected_;
        pending_undo_label_ = std::string(label);
        undo_pending_ = true;
    }

    // Coalesced undo for continuous Inspector numeric drags / sliders:
    // merges rapid ticks with the same tag within 0.85s into ONE clean timeline step!
    void push_undo_coalesced(u64 tag, std::string_view label) {
        if (undo_pending_ && tag != 0u && last_coalesce_tag_ == tag &&
            (ui_time_sec_ - last_coalesce_time_) < 0.85) {
            last_coalesce_time_ = ui_time_sec_;
            return;
        }
        push_undo(label);
        last_coalesce_tag_ = tag;
        last_coalesce_time_ = ui_time_sec_;
    }

    // Capture each entity's live displayed transform right before a timeline jump so
    // Temporal Glide smoothly interpolates from current visual pose -> restored pose at 150 FPS!
    void capture_glide_before_restore() {
        ensure_entity_guids();
        std::unordered_map<u64, ChronoGlide> snap;
        snap.reserve(entities.size());
        for (const auto& e : entities) {
            if (e.guid == 0u) continue;
            auto it = chrono_glide_.find(e.guid);
            if (it != chrono_glide_.end()) {
                snap[e.guid] = it->second; // preserve live mid-flight pose for silky rapid taps!
            } else {
                snap[e.guid] = ChronoGlide{e.position, e.rotation_deg, e.scale};
            }
        }
        chrono_glide_ = std::move(snap);
    }

    void chrono_jump_to(usize target_idx, renderer::WorldRenderer& world, bool show_toast = false) {
        if (!editor_mode) {
            toast("Undo / Redo is disabled during Play (F5 to stop)");
            return;
        }
        flush_undo();
        if (chrono_nodes_.empty()) return;
        target_idx = std::min(target_idx, chrono_nodes_.size() - 1);
        if (target_idx == chrono_cursor_) {
            chrono_hud_timer_ = std::max(chrono_hud_timer_, 3.2f);
            return;
        }
        const std::vector<u64> guids_before_jump = entity_guid_list();
        const bool going_back = (target_idx < chrono_cursor_);
        const std::string action_name = going_back
            ? chrono_nodes_[chrono_cursor_].label
            : chrono_nodes_[target_idx].label;

        capture_glide_before_restore();

        // Track poly_mesh counts before restore so changed editable meshes re-upload cleanly
        std::unordered_map<u64, std::pair<usize, usize>> prev_poly_sig;
        for (const auto& e : entities) {
            if (e.guid != 0u && e.poly_mesh.has_value()) {
                prev_poly_sig[e.guid] = {e.poly_mesh->vertices.size(), e.poly_mesh->faces.size()};
            }
        }

        // Walk the steps between the current state and the target (entity plan step 3.7).
        if (target_idx < chrono_cursor_) {
            for (usize i = chrono_cursor_; i > target_idx; --i) apply_chrono_step(chrono_nodes_[i], false);
        } else {
            for (usize i = chrono_cursor_ + 1; i <= target_idx; ++i) apply_chrono_step(chrono_nodes_[i], true);
        }
        const ChronoNode& dst = chrono_nodes_[target_idx];
        selected = dst.selected;
        multi_selected_ = dst.multi_selected;
        chrono_cursor_ = target_idx;
        clamp_selection_after_history();
        // Selection comes from the history node; other index references follow their entity by guid.
        actor_studio_.bound_entity_idx = nova::editor::remap_index(
            actor_studio_.bound_entity_idx, guids_before_jump, nova::editor::GuidIndex(entity_guid_list()));

        // Prune glide entries that already match target pose or no longer exist
        for (auto it = chrono_glide_.begin(); it != chrono_glide_.end(); ) {
            const CraftEntity* match = nullptr;
            for (const auto& e : entities) {
                if (e.guid == it->first) { match = &e; break; }
            }
            if (!match || (!chrono_vec3_diff(it->second.pos, match->position) &&
                           !chrono_vec3_diff(it->second.rot, match->rotation_deg) &&
                           !chrono_vec3_diff(it->second.scale, match->scale))) {
                it = chrono_glide_.erase(it);
            } else {
                ++it;
            }
        }

        // Re-sync any editable PolyMesh GPU buffers that changed across the jump
        for (auto& e : entities) {
            if (!e.poly_mesh.has_value()) continue;
            auto it = prev_poly_sig.find(e.guid);
            if (it == prev_poly_sig.end() ||
                it->second.first != e.poly_mesh->vertices.size() ||
                it->second.second != e.poly_mesh->faces.size()) {
                sync_poly_mesh_to_gpu(e, world);
            }
        }

        world.invalidate_contact_ao();
        world.invalidate_shadows();
        chrono_hud_timer_ = 3.8f;
        if (show_toast) {
            toast(std::format("{} · {} ({}/{})",
                              going_back ? "Undo" : "Redo",
                              action_name,
                              chrono_cursor_,
                              chrono_nodes_.size() - 1));
        }
    }

    void undo(renderer::WorldRenderer& world) {
        flush_undo();
        if (chrono_nodes_.empty() || chrono_cursor_ == 0) {
            chrono_hud_timer_ = std::max(chrono_hud_timer_, 2.0f);
            toast("Chrono: at start of history");
            return;
        }
        chrono_jump_to(chrono_cursor_ - 1, world, false);
    }

    void redo(renderer::WorldRenderer& world) {
        flush_undo();
        if (chrono_nodes_.empty() || chrono_cursor_ + 1 >= chrono_nodes_.size()) {
            chrono_hud_timer_ = std::max(chrono_hud_timer_, 2.0f);
            toast("Chrono: at latest state");
            return;
        }
        chrono_jump_to(chrono_cursor_ + 1, world, false);
    }

    // Critically-damped exponential spring for silky 60-150 FPS Temporal Glide on Undo/Redo/Scrub!
    void tick_chrono_glide(f32 dt, renderer::WorldRenderer& world) {
        if (chrono_hud_timer_ > 0.0f && !chrono_scrubbing_) {
            chrono_hud_timer_ = std::max(0.0f, chrono_hud_timer_ - dt);
        }
        if (chrono_glide_.empty()) return;
        const f32 alpha = 1.0f - std::exp(-24.0f * std::clamp(dt, 0.0f, 0.05f));
        auto shortest_angle_step = [alpha](f32 cur, f32 dst) noexcept -> f32 {
            f32 diff = std::fmod(dst - cur + 540.0f, 360.0f) - 180.0f;
            if (std::abs(diff) < 1e-3f) return dst;
            return cur + diff * alpha;
        };
        bool any_moved = false;
        for (auto it = chrono_glide_.begin(); it != chrono_glide_.end(); ) {
            const CraftEntity* target = nullptr;
            for (const auto& e : entities) {
                if (e.guid == it->first) { target = &e; break; }
            }
            if (!target) {
                it = chrono_glide_.erase(it);
                continue;
            }
            auto& g = it->second;
            g.pos.x += (target->position.x - g.pos.x) * alpha;
            g.pos.y += (target->position.y - g.pos.y) * alpha;
            g.pos.z += (target->position.z - g.pos.z) * alpha;
            g.rot.x = shortest_angle_step(g.rot.x, target->rotation_deg.x);
            g.rot.y = shortest_angle_step(g.rot.y, target->rotation_deg.y);
            g.rot.z = shortest_angle_step(g.rot.z, target->rotation_deg.z);
            g.scale.x += (target->scale.x - g.scale.x) * alpha;
            g.scale.y += (target->scale.y - g.scale.y) * alpha;
            g.scale.z += (target->scale.z - g.scale.z) * alpha;
            any_moved = true;
            const bool done = !chrono_vec3_diff(g.pos, target->position) &&
                              !chrono_vec3_diff(g.rot, target->rotation_deg) &&
                              !chrono_vec3_diff(g.scale, target->scale);
            if (done) {
                it = chrono_glide_.erase(it);
            } else {
                ++it;
            }
        }
        if (any_moved) {
            world.invalidate_contact_ao();
        }
    }

    // Visual draw item with zero-cost fast path when idle and silky Temporal Glide while rewinding!
    [[nodiscard]] renderer::WorldDrawItem to_visual_draw_item(const CraftEntity& e) const noexcept {
        renderer::WorldDrawItem di = e.to_draw_item();
        if (editor_mode && show_vgeo_col_proxies_ && e.vgeo.valid()) {
            di.vgeo_slice_mask |= e.vgeo_collision_mask;
        }
        if (chrono_glide_.empty() || e.guid == 0u) return di;
        auto it = chrono_glide_.find(e.guid);
        if (it == chrono_glide_.end()) return di;
        const ChronoGlide& g = it->second;
        di.transform = math::translate(g.pos)
                     * math::rotate({0, 1, 0}, math::radians(g.rot.y))
                     * math::rotate({1, 0, 0}, math::radians(g.rot.x))
                     * math::rotate({0, 0, 1}, math::radians(g.rot.z))
                     * math::scale(g.scale);
        return di;
    }

    void enter_play_mode() {
        if (!editor_mode) return;
        flush_undo(); // commit the last editor edit before Play starts
        reset_wiring_runtime();
        if (physics_sim_in_editor_) {
            physics_sim_in_editor_ = false;
            if (!editor_sim_snapshot_.empty()) {
                entities = editor_sim_snapshot_;
                editor_sim_snapshot_.clear();
            }
        }
        piloted_camera_entity = -1;
        play_snapshot_ = entities;
        trim_components_of(play_snapshot_);
        // Everything else Play can change and Stop must restore (entities alone were restored before).
        play_sky_snapshot_ = sky;
        play_selected_snapshot_ = selected;
        play_multi_selected_snapshot_ = multi_selected_;
        play_bound_actor_snapshot_ = actor_studio_.bound_entity_idx;
        rebuild_rigid_body_world();
        pre_play_layout_ = viewport_layout;
        if (!play_fullscreen) {
            viewport_layout = ViewportLayout::Single;
        }
        editor_mode = false;
        play_mouse_captured = true; // Capture mouse immediately for gameplay so mouse NEVER reacts with Studio UI!
        play_spawn_from_pawn_req = true;
        dragging_prefab_ = -1;
        active_gizmo_axis_ = -1;
        modal_transform_active_ = false;
        modal_transform_req_start_ = false;
        physics_scale_dirty_pending_ = false;
        ortho_drag_pane_ = -1;
        active_slider_id_ = 0;
        open_top_menu_ = -1;
        open_vp_menu_ = -1;
        dual_shading_menu_pane_ = -1;
        show_play_menu_ = false;
        show_ctx_menu_ = false;
        game_flow_begin_play(); // Phase H.1: new play-through (lives, checkpoint, clock)
        toast(play_fullscreen
                  ? "PLAY FULLSCREEN (ESC: Pause Menu | F5: Stop and return to Studio)"
                  : "PLAY IN VIEWPORT (ESC: Free Mouse for UI | F5: Stop)");
    }

    void stop_play_mode(renderer::WorldRenderer& world) {
        if (editor_mode) return;
        if (standalone_game_mode) {
            // An exported game has no Studio behind it: every "Stop Play" path (pause menu, Game Over,
            // ESC fallbacks) becomes Quit. The frame loop closes the window.
            standalone_quit_requested = true;
            return;
        }
        reset_wiring_runtime(); // pending delayed signals must not fire into the restored editor scene
        script_engine_.reset_instances();
        script_engine_.clear_vars();
        pending_script_load_scene_.clear();
        pawn_sys_.blueprint.reset_runtime();
        pawn_sys_.clear_events();
        pawn_sys_.state.health = pawn_sys_.state.max_health;
        pawn_sys_.state.stamina = 100.0f;
        pawn_sys_.state.ammo = pawn_sys_.state.max_ammo;
        if (!play_snapshot_.empty()) {
            entities = play_snapshot_;
            // Indices taken at Play start are valid again: `entities` is exactly the pre-Play vector.
            selected = play_selected_snapshot_;
            multi_selected_ = play_multi_selected_snapshot_;
            actor_studio_.bound_entity_idx = play_bound_actor_snapshot_;
            if (selected >= static_cast<int>(entities.size())) {
                selected = static_cast<int>(entities.size()) - 1;
            }
            world.invalidate_contact_ao();
        }
        sky = play_sky_snapshot_; // time of day / lighting changed by scripts or F9 during Play
        fracture_bridge_.reset();
        fracture_backend_.reset();
        fracture_sys_.clear();
        jolt_buoyancy_.reset();
        clear_houdini_fx();
        reset_fracture_mega_meshes(world);
        rigid_world_.clear();
        pawn_character_ = physics::kInvalidCharacter; // clear() destroyed it; Play creates a new one
        for (auto& e : entities) e.phys.body_id = physics::kInvalidBody;
        physics_world_dirty_ = true;
        viewport_layout = pre_play_layout_;
        play_mouse_captured = false;
        editor_mode = true;
        toast("Returned to NOVA Studio Editor");
        game_flow_end_play(world); // after a level switch: the edited scene comes back from its temp file
    }

    void toast(std::string msg) {
        status_toast = std::move(msg);
        toast_timer = 3.2f;
    }

    // Toggle F9 NOVA MegaLights Showcase (64..320 simultaneous Point / Spot / Rect / IES lights + Night Twilight Sky!)
