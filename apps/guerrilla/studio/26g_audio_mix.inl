public:
    // ============================================================ PHASE I.1: MUSIC & MIXER
    // * Player mixer: Master + one volume / mute per bus (Effects, Music, Voice, Ambient, Interface), kept in
    //   <Assets>/Saves/audio_settings.json and shared by the Studio panel, HTML menus and Lua.
    // * Music player: looping .wav/.ogg tracks on the Music bus with crossfades. Each level can name its music
    //   (Game Rules panel, saved with the scene); Play starts it, Load Level crossfades to the next level's music.
    // * Pause freezes the Effects / Voice / Ambient buses only: music and menu sounds keep playing.
    // Graph commands PlayMusic / StopMusic, nova.play_music / stop_music / set_volume / get_volume, and the HTML
    // commands music:<file>, stop_music, volume:<bus>:<0..1>, mute:<bus>, unmute:<bus> all land here.

    static constexpr f32 kDefaultMusicFade = 1.5f;

    // ---- Mixer ------------------------------------------------------------------------------------------------
    // bus: "master" or an audio bus name / alias ("sfx", "effects", "music", "voice", "ambient", "ui" ...).
    bool mixer_set_volume(std::string_view bus, f32 v) {
        audio_mix_load_once();
        v = std::clamp(v, 0.0f, 1.0f);
        if (bus == "master") {
            mix_master_ = v;
        } else {
            audio::AudioBus b{};
            if (!audio::parse_audio_bus(bus, b)) return false;
            mix_volume_[static_cast<usize>(b)] = v;
        }
        apply_audio_mix();
        audio_mix_dirty_ = true;
        return true;
    }
    [[nodiscard]] bool mixer_get_volume(std::string_view bus, f32& out) {
        audio_mix_load_once();
        if (bus == "master") {
            out = mix_master_;
            return true;
        }
        audio::AudioBus b{};
        if (!audio::parse_audio_bus(bus, b)) return false;
        out = mix_volume_[static_cast<usize>(b)];
        return true;
    }
    bool mixer_set_muted(std::string_view bus, bool muted) {
        audio_mix_load_once();
        if (bus == "master") {
            mix_master_muted_ = muted;
        } else {
            audio::AudioBus b{};
            if (!audio::parse_audio_bus(bus, b)) return false;
            mix_muted_[static_cast<usize>(b)] = muted;
        }
        apply_audio_mix();
        audio_mix_dirty_ = true;
        return true;
    }
    [[nodiscard]] bool mixer_muted(std::string_view bus) {
        audio_mix_load_once();
        if (bus == "master") return mix_master_muted_;
        audio::AudioBus b{};
        return audio::parse_audio_bus(bus, b) && mix_muted_[static_cast<usize>(b)];
    }

    // Pushes the player mixer into the audio world (bus gains / mutes; Master is read by the audio thread).
    void apply_audio_mix() noexcept {
        for (usize i = 0; i < audio::kAudioBusCount; ++i) {
            const auto b = static_cast<audio::AudioBus>(i);
            audio_world_.set_bus_gain(b, mix_volume_[i]);
            audio_world_.set_bus_muted(b, mix_muted_[i]);
        }
        mix_master_gain_.store(mix_master_muted_ ? 0.0f : mix_master_, std::memory_order_relaxed);
    }
    // Master gain for the audio callback: the Studio's SFX volume times the player's Master volume.
    [[nodiscard]] f32 audio_output_gain() const noexcept {
        return sfx_master_vol_ * mix_master_gain_.load(std::memory_order_relaxed);
    }

    // HTML bindings (game menus): audio.master / audio.music ... as 0..1 values, "73%" as text.
    bool audio_ui_value(std::string_view id, f32& out) {
        if (!id.starts_with("audio.")) return false;
        return mixer_get_volume(id.substr(6), out);
    }
    bool audio_ui_text(std::string_view id, std::string& out) {
        if (!id.starts_with("audio.")) return false;
        const std::string_view bus = id.substr(6);
        if (bus == "track") {
            out = music_tracks_.empty() || music_tracks_.back().fade_rate < 0.0f
                      ? std::string()
                      : filename_utf8(std::filesystem::path(music_tracks_.back().path));
            return true;
        }
        f32 v = 0.0f;
        if (!mixer_get_volume(bus, v)) return false;
        out = mixer_muted(bus) ? std::string("Muted") : std::format("{}%", static_cast<int>(std::lround(v * 100.0f)));
        return true;
    }

    // ---- Music ------------------------------------------------------------------------------------------------
    // Plays `path` (relative to Assets, or absolute) looping on the Music bus, crossfading from the current track
    // over `fade` seconds (negative = default). An empty path plays the level's music. Returns false when the
    // file cannot be read (the current music keeps playing).
    bool music_play(std::string_view path, f32 fade = -1.0f) {
        const bool level = path.empty();
        const std::string p = level ? level_music_path_ : std::string(path);
        if (p.empty()) return false;
        if (fade < 0.0f) fade = kDefaultMusicFade;
        audio_mix_load_once();
        const f32 base = level ? std::clamp(level_music_volume_, 0.0f, 2.0f) : 1.0f;
        // Already playing (and not fading out): only the volume may change.
        if (!music_tracks_.empty()) {
            MusicTrack& cur = music_tracks_.back();
            if (cur.fade_rate >= 0.0f && cur.path == p) {
                cur.base_gain = base;
                cur.level = level;
                return true;
            }
        }
        std::shared_ptr<audio::AudioClip> clip = music_clip(p);
        if (!clip) {
            toast("Music not found or not a readable .wav/.ogg: " + p);
            return false;
        }
        for (MusicTrack& t : music_tracks_) {
            if (t.fade_rate >= 0.0f) t.fade_rate = fade > 0.0f ? -1.0f / fade : -1.0e6f;
        }
        MusicTrack t{};
        t.path = p;
        t.level = level;
        t.base_gain = base;
        t.fade = fade > 0.0f ? 0.0f : 1.0f;
        t.fade_rate = fade > 0.0f ? 1.0f / fade : 0.0f;
        t.voice = audio_world_.play(clip, music_source(t));
        if (!t.voice.valid()) return false;
        music_tracks_.push_back(std::move(t));
        return true;
    }
    // Fades every track out over `fade` seconds (negative = default, 0 = now).
    void music_stop(f32 fade = -1.0f) {
        if (fade < 0.0f) fade = kDefaultMusicFade;
        for (MusicTrack& t : music_tracks_) t.fade_rate = fade > 0.0f ? -1.0f / fade : -1.0e6f;
        if (fade <= 0.0f) tick_music(0.0f);
    }
    [[nodiscard]] bool music_playing() const noexcept {
        for (const MusicTrack& t : music_tracks_) {
            if (t.fade_rate >= 0.0f) return true;
        }
        return false;
    }

    // Per frame (editor and Play, real frame time): music fades and the deferred settings save.
    void tick_audio(f32 frame_dt) {
        audio_mix_load_once();
        tick_music(std::max(frame_dt, 0.0f));
        if (audio_mix_dirty_) {
            audio_mix_save_t_ += frame_dt;
            if (audio_mix_save_t_ > 0.75f) {
                audio_mix_dirty_ = false;
                audio_mix_save_t_ = 0.0f;
                (void)save_audio_settings();
            }
        }
    }

    // ---- Level music hooks (game flow) ----------------------------------------------------------------------
    void music_begin_play() {
        music_stop(0.0f);
        if (!level_music_path_.empty()) (void)music_play({}, 1.0f);
    }
    void music_end_play() {
        music_stop(0.0f);
    }
    // A new level is in: its own music crossfades in; without one, the previous level's music fades out
    // (music started by a script or a graph keeps playing).
    void music_level_loaded() {
        if (!level_music_path_.empty()) {
            (void)music_play({}, -1.0f);
            return;
        }
        for (MusicTrack& t : music_tracks_) {
            if (t.level && t.fade_rate >= 0.0f) t.fade_rate = -1.0f / kDefaultMusicFade;
        }
    }

    // Graph commands PlayMusic / StopMusic (any target). arg_num 0 = the default fade.
    void execute_music_command(gameplay::actor::ActorCommand c, const nova::world::Event& ev) {
        using gameplay::actor::ActorCommand;
        if (editor_mode) return;
        const f32 fade = ev.value > 0.0f ? ev.value : -1.0f;
        if (c == ActorCommand::PlayMusic) {
            if (ev.tag.empty() && level_music_path_.empty()) {
                toast("Play Music: no file given and the level has no music");
                return;
            }
            (void)music_play(ev.tag, fade);
        } else if (c == ActorCommand::StopMusic) {
            music_stop(fade);
        }
    }

    // ---- Studio UI: level music + mixer (Level Wiring side panel, under Game Rules) ------------------------
    void draw_audio_mix_panel(renderer::UiCtx& uictx, renderer::UiOverlay& ui, f32 sc) {
        audio_mix_load_once();
        const renderer::UiTheme& theme = renderer::kNovaStudioTheme;
        const Vec4 col{0.40f, 0.86f, 0.62f, 1.0f};
        const Vec4 col_danger{0.95f, 0.36f, 0.32f, 1.0f};
        const f32 bw = uictx.w;
        uictx.y += 10.0f * sc;
        ui.text(uictx.x, uictx.y, "LEVEL MUSIC", theme.font_caption * sc, theme.muted_text);
        uictx.y += 20.0f * sc;
        const std::string shown = level_music_path_.empty() ? std::string("(none)")
                                                            : filename_utf8(std::filesystem::path(level_music_path_));
        ui.text(uictx.x, uictx.y, renderer::ui_fit_label(ui, shown, theme.font_body * sc, bw), theme.font_body * sc,
                level_music_path_.empty() ? theme.muted_text : col);
        uictx.y += 22.0f * sc;
        const f32 b3 = (bw - 12.0f * sc) / 3.0f;
        if (uictx.button_at(uictx.x, uictx.y, b3, 22.0f * sc, "Pick...", false, col, theme.font_caption,
                            "Choose a .wav / .ogg for this level (copied into Assets/Music if outside)")) {
            const std::filesystem::path fp = open_wav_file_dialog();
            if (!fp.empty()) {
                const std::string rel = music_asset_path(fp);
                if (!rel.empty()) {
                    level_music_path_ = rel;
                    scene_dirty = true;
                    if (!editor_mode) (void)music_play({}, -1.0f);
                }
            }
        }
        if (uictx.button_at(uictx.x + b3 + 6.0f * sc, uictx.y, b3, 22.0f * sc, music_playing() ? "Stop" : "Preview",
                            music_playing(), col, theme.font_caption, "Listen to the level music in the editor")) {
            if (music_playing()) music_stop(0.3f);
            else (void)music_play({}, 0.3f);
        }
        if (uictx.button_at(uictx.x + (b3 + 6.0f * sc) * 2.0f, uictx.y, b3, 22.0f * sc, "Clear", false, col_danger,
                            theme.font_caption, "This level plays no music") && !level_music_path_.empty()) {
            level_music_path_.clear();
            scene_dirty = true;
            music_level_loaded();
        }
        uictx.y += 28.0f * sc;
        if (uictx.property_slider(8621, "Music Volume", level_music_volume_, 0.0f, 1.5f, col, "%.2f")) {
            scene_dirty = true;
            for (MusicTrack& t : music_tracks_) {
                if (t.level) t.base_gain = std::clamp(level_music_volume_, 0.0f, 2.0f);
            }
        }

        uictx.y += 10.0f * sc;
        ui.text(uictx.x, uictx.y, "MIXER  (player settings)", theme.font_caption * sc, theme.muted_text);
        uictx.y += 20.0f * sc;
        auto row = [&](u32 id, const char* label, std::string_view bus, f32 peak) {
            f32 v = 0.0f;
            (void)mixer_get_volume(bus, v);
            const bool muted = mixer_muted(bus);
            const f32 mute_w = 44.0f * sc;
            const f32 x0 = uictx.x;
            const f32 w0 = uictx.w;
            const f32 y0 = uictx.y;
            uictx.w = w0 - mute_w - 6.0f * sc;
            if (uictx.property_slider(id, label, v, 0.0f, 1.0f, muted ? theme.muted_text : col, "%.2f")) {
                (void)mixer_set_volume(bus, v);
            }
            const f32 y1 = uictx.y;
            uictx.w = w0;
            if (uictx.button_at(x0 + w0 - mute_w, y0, mute_w, 20.0f * sc, muted ? "OFF" : "ON", !muted,
                                muted ? col_danger : col, theme.font_caption, "Mute / unmute")) {
                (void)mixer_set_muted(bus, !muted);
            }
            if (peak >= 0.0f) {  // live level meter under the slider
                const f32 mw = w0 - mute_w - 6.0f * sc;
                const f32 lv = std::clamp(peak, 0.0f, 1.0f);
                ui.rect(x0, y1 - 3.0f * sc, mw, 2.0f * sc, renderer::ui_alpha(theme.muted_text, 0.25f));
                ui.rect(x0, y1 - 3.0f * sc, mw * lv, 2.0f * sc, lv > 0.95f ? col_danger : col);
            }
            uictx.x = x0;
        };
        row(8630, "Master", "master", -1.0f);
        for (usize i = 0; i < audio::kAudioBusCount; ++i) {
            const auto b = static_cast<audio::AudioBus>(i);
            row(8631u + static_cast<u32>(i), audio::audio_bus_label(b), audio::audio_bus_name(b), audio_world_.bus_peak(b));
        }
        const char* lines[] = {"Graph: Play Music / Stop Music.", "Lua: nova.play_music / set_volume.",
                               "HTML: music:<file>  volume:music:0.5", "data-nova-bind=\"audio.music\""};
        for (const char* l : lines) {
            ui.text(uictx.x, uictx.y, l, theme.font_caption * sc, theme.muted_text);
            uictx.y += 16.0f * sc;
        }
    }

private:
    struct MusicTrack {
        std::string path;
        audio::VoiceId voice{};
        f32 base_gain = 1.0f;
        f32 fade = 1.0f;       // 0..1 crossfade position
        f32 fade_rate = 0.0f;  // per second; < 0 fading out (removed at 0)
        bool level = false;    // the level's music (replaced by the next level's)
    };

    [[nodiscard]] static audio::AudioSource music_source(const MusicTrack& t) noexcept {
        audio::AudioSource src{};
        // Equal-power crossfade: the sum of two crossing tracks keeps a steady loudness.
        src.gain = t.base_gain * std::sin(std::clamp(t.fade, 0.0f, 1.0f) * 1.5707963f);
        src.pitch = 1.0f;
        src.spatial_blend = 0.0f;
        src.reverb_send = 0.0f;
        src.looping = true;
        src.bus = audio::AudioBus::Music;
        return src;
    }

    void tick_music(f32 dt) {
        for (MusicTrack& t : music_tracks_) {
            if (t.fade_rate != 0.0f) t.fade = std::clamp(t.fade + t.fade_rate * dt, 0.0f, 1.0f);
            if (t.fade_rate > 0.0f && t.fade >= 1.0f) t.fade_rate = 0.0f;
            if (t.fade_rate < 0.0f && t.fade <= 0.0f) {
                (void)audio_world_.stop(t.voice);
                t.voice = {};
                continue;
            }
            if (!audio_world_.update(t.voice, music_source(t))) t.voice = {}; // ended or stopped elsewhere
        }
        std::erase_if(music_tracks_, [](const MusicTrack& t) { return !t.voice.valid(); });
    }

    [[nodiscard]] std::filesystem::path music_resolve(std::string_view p) {
        std::filesystem::path fp(p);
        if (!fp.is_absolute()) {
            ensure_vfs_initialized();
            fp = asset_vfs_.root() / fp;
        }
        return fp;
    }
    std::shared_ptr<audio::AudioClip> music_clip(const std::string& p) {
        if (auto it = music_clip_cache_.find(p); it != music_clip_cache_.end() && it->second) return it->second;
        std::shared_ptr<audio::AudioClip> clip = load_wav_clip(music_resolve(p));
        if (clip && clip->frame_count() == 0) clip.reset();
        if (clip) {
            if (music_clip_cache_.size() >= 8u) music_clip_cache_.clear(); // a few long tracks at most
            music_clip_cache_[p] = clip;
        }
        return clip;
    }
    // A picked file as the path saved with the level: relative to Assets, copied to Assets/Music when outside.
    [[nodiscard]] std::string music_asset_path(const std::filesystem::path& fp) {
        if (!audio::is_supported_audio_extension(fp)) {
            toast("Music must be a .wav or .ogg file");
            return {};
        }
        ensure_vfs_initialized();
        const std::filesystem::path root = asset_vfs_.root();
        if (root.empty()) return path_generic_utf8(fp);
        std::error_code ec;
        auto rel = std::filesystem::relative(fp, root, ec);
        if (!ec && !rel.empty() && !rel.native().starts_with(std::filesystem::path("..").native())) {
            return path_generic_utf8(rel);
        }
        const std::filesystem::path dst = root / "Music" / fp.filename();
        std::filesystem::create_directories(dst.parent_path(), ec);
        std::filesystem::copy_file(fp, dst, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            toast("Could not copy the music into Assets/Music: " + ec.message());
            return path_generic_utf8(fp);
        }
        music_clip_cache_.erase(path_generic_utf8(std::filesystem::path("Music") / fp.filename()));
        return path_generic_utf8(std::filesystem::path("Music") / fp.filename());
    }

    // ---- audio_settings.json ------------------------------------------------------------------------------
    [[nodiscard]] std::filesystem::path audio_settings_path() {
        ensure_vfs_initialized();
        const std::filesystem::path root = asset_vfs_.root();
        return (root.empty() ? std::filesystem::path("Saves") : root / "Saves") / "audio_settings.json";
    }
    bool save_audio_settings() {
        std::string s = "{\n  \"version\": 1,\n";
        s += std::format("  \"master\": {{\"volume\": {:.3f}, \"muted\": {}}}", mix_master_, mix_master_muted_);
        for (usize i = 0; i < audio::kAudioBusCount; ++i) {
            s += std::format(",\n  \"{}\": {{\"volume\": {:.3f}, \"muted\": {}}}",
                             audio::audio_bus_name(static_cast<audio::AudioBus>(i)), mix_volume_[i], mix_muted_[i]);
        }
        s += "\n}\n";
        const std::filesystem::path p = audio_settings_path();
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
        return nova::core::write_file_atomic(p, s).has_value();
    }
    void load_audio_settings() {
        std::ifstream f(audio_settings_path(), std::ios::binary);
        if (!f.is_open()) return;
        const std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        // Minimal reader for the file save_audio_settings writes: "<bus>": {"volume": x, "muted": b}
        auto read = [&](std::string_view key, f32& vol, bool& muted) {
            const usize k = s.find(std::format("\"{}\"", key));
            if (k == std::string::npos) return;
            const usize end = s.find('}', k);
            const usize v = s.find("\"volume\"", k);
            if (v != std::string::npos && v < end) {
                const usize c = s.find(':', v);
                if (c != std::string::npos) vol = std::clamp(std::strtof(s.c_str() + c + 1, nullptr), 0.0f, 1.0f);
            }
            const usize m = s.find("\"muted\"", k);
            if (m != std::string::npos && m < end) {
                const usize c = s.find(':', m);
                const usize t = c == std::string::npos ? std::string::npos : s.find_first_not_of(" \t", c + 1);
                if (t != std::string::npos) muted = s.compare(t, 4, "true") == 0;
            }
        };
        read("master", mix_master_, mix_master_muted_);
        for (usize i = 0; i < audio::kAudioBusCount; ++i) {
            bool m = mix_muted_[i];
            read(audio::audio_bus_name(static_cast<audio::AudioBus>(i)), mix_volume_[i], m);
            mix_muted_[i] = m;
        }
    }
    void audio_mix_load_once() {
        if (audio_mix_loaded_) return;
        audio_mix_loaded_ = true;
        load_audio_settings();
        apply_audio_mix();
    }

    // Player mixer
    f32 mix_master_ = 1.0f;
    bool mix_master_muted_ = false;
    std::array<f32, audio::kAudioBusCount> mix_volume_{1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    std::array<bool, audio::kAudioBusCount> mix_muted_{};
    std::atomic<f32> mix_master_gain_{1.0f};   // read by the audio thread
    bool audio_mix_loaded_ = false;
    bool audio_mix_dirty_ = false;
    f32 audio_mix_save_t_ = 0.0f;
    // Music
    std::vector<MusicTrack> music_tracks_{};   // the last one is the current track; older ones fade out
    std::unordered_map<std::string, std::shared_ptr<audio::AudioClip>> music_clip_cache_{};
    // Level settings (saved with the scene: level_music / level_music_vol)
    std::string level_music_path_{};
    f32 level_music_volume_ = 0.8f;

public:
