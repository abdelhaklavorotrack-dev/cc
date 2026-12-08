#pragma once

#include "nova/audio/dsp.hpp"
#include "nova/audio/rt_core.hpp"
#include "nova/math/math.hpp"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <vector>

namespace nova::audio {

// Mixer buses. Every voice plays through exactly one bus; each bus has a volume, a mute and a pause.
// Pausing a bus freezes its voices in place (they resume where they stopped); Master is the overall gain.
enum class AudioBus : u8 { Sfx = 0, Music = 1, Voice = 2, Ambient = 3, Ui = 4, Count = 5 };
inline constexpr usize kAudioBusCount = static_cast<usize>(AudioBus::Count);

[[nodiscard]] constexpr const char* audio_bus_name(AudioBus b) noexcept {
    switch (b) {
        case AudioBus::Sfx:     return "sfx";
        case AudioBus::Music:   return "music";
        case AudioBus::Voice:   return "voice";
        case AudioBus::Ambient: return "ambient";
        case AudioBus::Ui:      return "ui";
        default:                return "sfx";
    }
}
[[nodiscard]] constexpr const char* audio_bus_label(AudioBus b) noexcept {
    switch (b) {
        case AudioBus::Sfx:     return "Effects";
        case AudioBus::Music:   return "Music";
        case AudioBus::Voice:   return "Voice";
        case AudioBus::Ambient: return "Ambient";
        case AudioBus::Ui:      return "Interface";
        default:                return "Effects";
    }
}
// Accepts the names above (case-insensitive) plus "sound"/"effects"/"fx" (Sfx), "dialog"/"dialogue"/"vo" (Voice),
// "ambience"/"env" (Ambient), "interface"/"menu" (Ui). Returns false for anything else.
[[nodiscard]] bool parse_audio_bus(std::string_view name, AudioBus& out) noexcept;

struct AudioClip {
    u32 sample_rate = 0;
    u32 channels = 1; // 1 = mono_samples, 2 = interleaved stereo_samples (fallback to mono_samples if empty)
    std::vector<f32> mono_samples;
    std::vector<f32> stereo_samples; // interleaved [L0, R0, L1, R1, ...] when channels == 2

    [[nodiscard]] usize frame_count() const noexcept {
        if (channels == 2u && stereo_samples.size() >= 2u) return stereo_samples.size() / 2u;
        return mono_samples.size();
    }
    [[nodiscard]] bool is_stereo() const noexcept {
        return channels == 2u && stereo_samples.size() >= 2u;
    }
};

struct AudioListener {
    math::Vec3 position;
    math::Vec3 velocity;
    math::Vec3 forward{0.0f, 0.0f, -1.0f};
    math::Vec3 up{0.0f, 1.0f, 0.0f};
};

struct AudioSource {
    math::Vec3 position;
    math::Vec3 velocity;
    math::Vec3 direction{0.0f, 0.0f, -1.0f};
    f32 gain = 1.0f;
    f32 pitch = 1.0f;          // playback pitch multiplier (0.25 .. 4.0) with Catmull-Rom cubic interpolation
    f32 spatial_blend = 1.0f;  // 0.0 = pure full-width stereo 2D (weapons/UI), 1.0 = full 3D spatialized
    f32 reverb_send = 0.0f;    // 0.0 .. 1.0 send level into the stereo acoustic reverb bus
    f32 air_absorption = 0.0f; // 0.0 .. 1.0 distance-based high-frequency air attenuation
    f32 reference_distance = 1.0f;
    f32 max_distance = 100.0f;
    f32 rolloff = 1.0f;
    f32 inner_cone_degrees = 360.0f;
    f32 outer_cone_degrees = 360.0f;
    f32 outer_cone_gain = 0.0f;
    f32 low_pass_hz = 20000.0f;
    bool looping = false;
    AudioBus bus = AudioBus::Sfx;
};

struct ReverbConfig {
    f32 room_size = 0.72f; // 0.2 (tight room) .. 0.92 (open canyon / hall)
    f32 damping = 0.42f;   // high-frequency decay absorption
    f32 wet_gain = 0.34f;  // master reverb return level
};

struct MasterEqConfig {
    bool enabled = false;
    f32 low_shelf_hz = 105.0f;
    f32 low_shelf_db = 3.2f;   // rich physical chest punch & warmth
    f32 high_shelf_hz = 4500.0f;
    f32 high_shelf_db = 1.8f;  // crisp mechanical snap & supersonic air
};

struct VoiceId {
    u32 value = 0;
    [[nodiscard]] constexpr bool valid() const noexcept { return value != 0; }
};

// Pro Thread-Safe Stereo & 3D Spatial Audio Mixer:
// - True Stereo + Mono clips with 4-point Catmull-Rom cubic pitch resampling
// - 3D Equal-Power Panning + Distance Rolloff + Doppler + Air-Absorption LPF
// - Built-in Stereo Schroeder/Freeverb Acoustic Reverb Bus (4 stereo combs + 2 all-pass diffusers)
// - Transparent Broadcast RMS Bus Compressor + Soft-Knee Peak Limiter + Live L/R Peak Meters
class SpatialAudioWorld {
public:
    SpatialAudioWorld();
    void set_listener(const AudioListener& listener) noexcept;
    void set_reverb(const ReverbConfig& cfg) noexcept;
    void set_reverb_pro(const dsp::ReverbProConfig& cfg) noexcept;
    void set_master_eq(const MasterEqConfig& cfg) noexcept;
    void set_binaural_enabled(bool enabled) noexcept { binaural_enabled_.store(enabled, std::memory_order_relaxed); }
    void set_lookahead_limiter_enabled(bool enabled) noexcept { lookahead_enabled_.store(enabled, std::memory_order_relaxed); }
    void set_master_gain(f32 gain) noexcept { master_gain_.store(gain, std::memory_order_relaxed); }
    // ---- Mixer buses (thread-safe, lock-free setters; changes ramp smoothly in mix()) ----
    void set_bus_gain(AudioBus bus, f32 gain) noexcept;
    [[nodiscard]] f32 bus_gain(AudioBus bus) const noexcept;
    void set_bus_muted(AudioBus bus, bool muted) noexcept;
    [[nodiscard]] bool bus_muted(AudioBus bus) const noexcept;
    void set_bus_paused(AudioBus bus, bool paused) noexcept;
    [[nodiscard]] bool bus_paused(AudioBus bus) const noexcept;
    // Peak level of the bus's voices in the last mix() block (after bus gain, before master / limiter)
    [[nodiscard]] f32 bus_peak(AudioBus bus) const noexcept;
    [[nodiscard]] usize bus_voice_count(AudioBus bus) const noexcept;
    // Stops every voice of one bus (click-free fade)
    void stop_bus(AudioBus bus) noexcept;
    [[nodiscard]] f32 master_gain() const noexcept { return master_gain_.load(std::memory_order_relaxed); }
    [[nodiscard]] VoiceId play(std::shared_ptr<const AudioClip> clip, const AudioSource& source = {});
    [[nodiscard]] bool update(VoiceId voice, const AudioSource& source) noexcept;
    [[nodiscard]] bool stop(VoiceId voice) noexcept;
    void stop_all() noexcept;
    void mix(std::span<f32> interleaved_stereo, u32 output_sample_rate);
    [[nodiscard]] usize active_voice_count() const noexcept;
    [[nodiscard]] f32 peak_l() const noexcept { return peak_l_.load(std::memory_order_relaxed); }
    [[nodiscard]] f32 peak_r() const noexcept { return peak_r_.load(std::memory_order_relaxed); }
    [[nodiscard]] f32 lufs_momentary() const noexcept { return lufs_m_.load(std::memory_order_relaxed); }
    [[nodiscard]] f32 true_peak_db() const noexcept { return true_peak_db_.load(std::memory_order_relaxed); }
    [[nodiscard]] f32 limiter_gr_db() const noexcept { return limiter_gr_db_.load(std::memory_order_relaxed); }

private:
    struct Voice {
        VoiceId id;
        std::shared_ptr<const AudioClip> clip;
        AudioSource source;
        f64 cursor = 0.0;
        f32 lp_l = 0.0f;
        f32 lp_r = 0.0f;
        bool lp_init = false;
        f32 smooth_l = 0.0f;
        f32 smooth_r = 0.0f;
        bool smooth_init = false;
        f32 stop_env = 1.0f;
        bool stopping = false;
        bool active = true;
        bool held = false; // its bus was paused: fade back in on resume
        dsp::BinauralState binaural{};
    };

    struct BiquadShelf {
        f32 b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        f32 z1_l = 0.0f, z2_l = 0.0f, z1_r = 0.0f, z2_r = 0.0f;
        void design_low_shelf(f32 sr, f32 freq, f32 gain_db) noexcept;
        void design_high_shelf(f32 sr, f32 freq, f32 gain_db) noexcept;
        void process(f32& l, f32& r) noexcept;
    };

    mutable std::mutex mutex_;
    AudioListener listener_;
    std::vector<Voice> voices_;
    u32 next_id_ = 1;
    // Pro DSP engine: 8-line Hadamard FDN Reverb, Binaural HeadModel, Lookahead Limiter & BS.1770 Loudness Meter
    dsp::FdnReverb fdn_reverb_;
    dsp::ReverbProConfig fdn_cfg_{};
    bool fdn_active_energy_ = false;
    dsp::HeadModel head_model_;
    dsp::LookaheadLimiter limiter_;
    dsp::LoudnessMeter loudness_;
    std::vector<f32> rev_scratch_l_;
    std::vector<f32> rev_scratch_r_;
    MasterEqConfig eq_cfg_{};
    u32 dsp_sr_ = 0;
    BiquadShelf eq_low_, eq_high_;
    f32 comp_env_ = 0.0f;
    std::atomic<bool> binaural_enabled_{false};
    std::atomic<bool> lookahead_enabled_{false};
    std::atomic<f32> master_gain_{1.0f};
    std::array<std::atomic<f32>, kAudioBusCount> bus_gain_{};
    std::array<std::atomic<bool>, kAudioBusCount> bus_muted_{};
    std::array<std::atomic<bool>, kAudioBusCount> bus_paused_{};
    std::array<std::atomic<f32>, kAudioBusCount> bus_peak_{};
    std::atomic<f32> peak_l_{0.0f};
    std::atomic<f32> peak_r_{0.0f};
    std::atomic<f32> lufs_m_{-100.0f};
    std::atomic<f32> true_peak_db_{-100.0f};
    std::atomic<f32> limiter_gr_db_{0.0f};
};

} // namespace nova::audio
