#include "nova/audio/spatial_audio.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace nova::audio {
namespace {

constexpr f32 kSpeedOfSound = 343.0f;
constexpr f32 kPi = 3.14159265358979323846f;

f32 finite_or(f32 value, f32 fallback) noexcept {
    return std::isfinite(value) ? value : fallback;
}

f32 source_attenuation(f32 distance, const AudioSource& source) noexcept {
    const f32 ref = std::max(finite_or(source.reference_distance, 1.0f), 0.01f);
    const f32 max_dist = std::max(finite_or(source.max_distance, 100.0f), ref);
    const f32 rolloff = std::max(finite_or(source.rolloff, 1.0f), 0.0f);
    const f32 d = std::clamp(distance, ref, max_dist);
    return ref / (ref + rolloff * (d - ref));
}

f32 cone_gain(const AudioSource& source, const math::Vec3& source_to_listener) noexcept {
    const f32 inner = std::clamp(finite_or(source.inner_cone_degrees, 360.0f), 0.0f, 360.0f);
    const f32 outer = std::clamp(finite_or(source.outer_cone_degrees, 360.0f), inner, 360.0f);
    if (inner >= 359.9f && outer >= 359.9f) return 1.0f;
    const math::Vec3 direction = math::normalize(source.direction);
    if (math::length(direction) < 1e-6f) return 1.0f;
    const f32 cosine = math::dot(direction, source_to_listener);
    const f32 cos_inner = std::cos(inner * (kPi / 360.0f));
    const f32 cos_outer = std::cos(outer * (kPi / 360.0f));
    const f32 blend = cos_inner > cos_outer ? std::clamp((cosine - cos_outer) / (cos_inner - cos_outer), 0.0f, 1.0f) : 1.0f;
    const f32 outer_gain = std::clamp(finite_or(source.outer_cone_gain, 0.0f), 0.0f, 1.0f);
    return outer_gain + (1.0f - outer_gain) * blend;
}

// 4-point Catmull-Rom cubic Hermite interpolation (eliminates aliasing on pitch-shifted gunshots & Doppler!)
inline f32 cubic_hermite(f32 y0, f32 y1, f32 y2, f32 y3, f32 t) noexcept {
    const f32 c0 = y1;
    const f32 c1 = 0.5f * (y2 - y0);
    const f32 c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const f32 c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

void sample_clip_stereo(const AudioClip& clip, f64 cursor, bool looping, f32& out_l, f32& out_r) noexcept {
    const usize count = clip.frame_count();
    if (count == 0) {
        out_l = out_r = 0.0f;
        return;
    }
    const f64 size = static_cast<f64>(count);
    if (looping) {
        cursor = std::fmod(cursor, size);
        if (cursor < 0.0) cursor += size;
    } else if (cursor < 0.0) {
        cursor = 0.0;
    }
    const usize i1 = std::min<usize>(static_cast<usize>(cursor), count - 1u);
    const f32 t = static_cast<f32>(cursor - static_cast<f64>(i1));
    auto idx_at = [&](std::ptrdiff_t k) noexcept -> usize {
        if (looping) {
            std::ptrdiff_t r = k % static_cast<std::ptrdiff_t>(count);
            if (r < 0) r += static_cast<std::ptrdiff_t>(count);
            return static_cast<usize>(r);
        }
        return static_cast<usize>(std::clamp<std::ptrdiff_t>(k, 0, static_cast<std::ptrdiff_t>(count - 1u)));
    };
    const usize i0 = idx_at(static_cast<std::ptrdiff_t>(i1) - 1);
    const usize i2 = idx_at(static_cast<std::ptrdiff_t>(i1) + 1);
    const usize i3 = idx_at(static_cast<std::ptrdiff_t>(i1) + 2);

    if (clip.is_stereo()) {
        const auto& s = clip.stereo_samples;
        out_l = cubic_hermite(s[i0 * 2u], s[i1 * 2u], s[i2 * 2u], s[i3 * 2u], t);
        out_r = cubic_hermite(s[i0 * 2u + 1u], s[i1 * 2u + 1u], s[i2 * 2u + 1u], s[i3 * 2u + 1u], t);
    } else {
        const auto& m = clip.mono_samples;
        const f32 v = cubic_hermite(m[i0], m[i1], m[i2], m[i3], t);
        out_l = v;
        out_r = v;
    }
}

} // namespace

void SpatialAudioWorld::BiquadShelf::design_low_shelf(f32 sr, f32 freq, f32 gain_db) noexcept {
    const f32 A = std::pow(10.0f, gain_db / 40.0f);
    const f32 w0 = 2.0f * kPi * std::clamp(freq, 20.0f, sr * 0.45f) / sr;
    const f32 cw = std::cos(w0), sw = std::sin(w0);
    const f32 alpha = sw * 0.5f * std::sqrt(2.0f);
    const f32 s2a = 2.0f * std::sqrt(A) * alpha;
    const f32 a0 = (A + 1.0f) + (A - 1.0f) * cw + s2a;
    const f32 inv = 1.0f / std::max(a0, 1e-6f);
    b0 = (A * ((A + 1.0f) - (A - 1.0f) * cw + s2a)) * inv;
    b1 = (2.0f * A * ((A - 1.0f) - (A + 1.0f) * cw)) * inv;
    b2 = (A * ((A + 1.0f) - (A - 1.0f) * cw - s2a)) * inv;
    a1 = (-2.0f * ((A - 1.0f) + (A + 1.0f) * cw)) * inv;
    a2 = ((A + 1.0f) + (A - 1.0f) * cw - s2a) * inv;
}

void SpatialAudioWorld::BiquadShelf::design_high_shelf(f32 sr, f32 freq, f32 gain_db) noexcept {
    const f32 A = std::pow(10.0f, gain_db / 40.0f);
    const f32 w0 = 2.0f * kPi * std::clamp(freq, 20.0f, sr * 0.45f) / sr;
    const f32 cw = std::cos(w0), sw = std::sin(w0);
    const f32 alpha = sw * 0.5f * std::sqrt(2.0f);
    const f32 s2a = 2.0f * std::sqrt(A) * alpha;
    const f32 a0 = (A + 1.0f) - (A - 1.0f) * cw + s2a;
    const f32 inv = 1.0f / std::max(a0, 1e-6f);
    b0 = (A * ((A + 1.0f) + (A - 1.0f) * cw + s2a)) * inv;
    b1 = (-2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw)) * inv;
    b2 = (A * ((A + 1.0f) + (A - 1.0f) * cw - s2a)) * inv;
    a1 = (2.0f * ((A - 1.0f) - (A + 1.0f) * cw)) * inv;
    a2 = ((A + 1.0f) - (A - 1.0f) * cw - s2a) * inv;
}

void SpatialAudioWorld::BiquadShelf::process(f32& l, f32& r) noexcept {
    const f32 ol = b0 * l + z1_l;
    z1_l = b1 * l - a1 * ol + z2_l;
    z2_l = b2 * l - a2 * ol;
    const f32 or_ = b0 * r + z1_r;
    z1_r = b1 * r - a1 * or_ + z2_r;
    z2_r = b2 * r - a2 * or_;
    if (std::abs(z1_l) < 1e-18f) z1_l = 0.0f;
    if (std::abs(z2_l) < 1e-18f) z2_l = 0.0f;
    if (std::abs(z1_r) < 1e-18f) z1_r = 0.0f;
    if (std::abs(z2_r) < 1e-18f) z2_r = 0.0f;
    l = ol;
    r = or_;
}

bool parse_audio_bus(std::string_view name, AudioBus& out) noexcept {
    char buf[16]{};
    usize n = 0;
    for (char c : name) {
        if (c == ' ' || c == '_' || c == '-') continue;
        if (n + 1 >= sizeof(buf)) return false;
        buf[n++] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    const std::string_view k(buf, n);
    if (k == "sfx" || k == "sound" || k == "sounds" || k == "effects" || k == "fx") { out = AudioBus::Sfx; return true; }
    if (k == "music" || k == "bgm") { out = AudioBus::Music; return true; }
    if (k == "voice" || k == "dialog" || k == "dialogue" || k == "vo" || k == "speech") { out = AudioBus::Voice; return true; }
    if (k == "ambient" || k == "ambience" || k == "env" || k == "environment") { out = AudioBus::Ambient; return true; }
    if (k == "ui" || k == "interface" || k == "menu") { out = AudioBus::Ui; return true; }
    return false;
}

SpatialAudioWorld::SpatialAudioWorld() {
    for (usize b = 0; b < kAudioBusCount; ++b) {
        bus_gain_[b].store(1.0f, std::memory_order_relaxed);
        bus_muted_[b].store(false, std::memory_order_relaxed);
        bus_paused_[b].store(false, std::memory_order_relaxed);
        bus_peak_[b].store(0.0f, std::memory_order_relaxed);
    }
    fdn_reverb_.init(48000.0f);
    head_model_.init(48000.0f);
    limiter_.init(48000.0f, -0.3f, 1.5f, 70.0f);
    loudness_.init(48000.0f);
    rev_scratch_l_.reserve(2048);
    rev_scratch_r_.reserve(2048);
    dsp_sr_ = 48000;
}

void SpatialAudioWorld::set_master_eq(const MasterEqConfig& cfg) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    eq_cfg_ = cfg;
    dsp_sr_ = 0; // force coefficient refresh on next mix()
}

void SpatialAudioWorld::set_listener(const AudioListener& listener) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    listener_ = listener;
    listener_.forward = math::normalize(listener_.forward);
    listener_.up = math::normalize(listener_.up);
    if (math::length(listener_.forward) < 1e-6f) listener_.forward = {0.0f, 0.0f, -1.0f};
    if (math::length(listener_.up) < 1e-6f) listener_.up = {0.0f, 1.0f, 0.0f};
}

void SpatialAudioWorld::set_reverb(const ReverbConfig& cfg) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    fdn_cfg_.rt60 = std::clamp(0.35f + cfg.room_size * 2.2f, 0.25f, 4.5f);
    fdn_cfg_.damping_hz = std::clamp(12000.0f * (1.0f - cfg.damping * 0.75f), 1200.0f, 14000.0f);
    fdn_cfg_.wet_db = (cfg.wet_gain <= 1e-4f) ? -60.0f : rt::lin_to_db(cfg.wet_gain);
    fdn_reverb_.set_config(fdn_cfg_);
}

void SpatialAudioWorld::set_reverb_pro(const dsp::ReverbProConfig& cfg) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    fdn_cfg_ = cfg;
    fdn_reverb_.set_config(fdn_cfg_);
}

VoiceId SpatialAudioWorld::play(std::shared_ptr<const AudioClip> clip, const AudioSource& source) {
    if (!clip || clip->sample_rate == 0u || clip->frame_count() == 0u) return {};
    std::lock_guard<std::mutex> lock(mutex_);
    if (next_id_ == 0u) ++next_id_;
    if (voices_.size() >= 64u) {
        voices_.front().stopping = true;
    }
    const VoiceId id{next_id_++};
    Voice v{};
    v.id = id;
    v.clip = std::move(clip);
    v.source = source;
    v.active = true;
    voices_.push_back(std::move(v));
    return id;
}

bool SpatialAudioWorld::update(VoiceId voice, const AudioSource& source) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (Voice& candidate : voices_) {
        if (candidate.id.value == voice.value && candidate.active && !candidate.stopping) {
            candidate.source = source;
            return true;
        }
    }
    return false;
}

bool SpatialAudioWorld::stop(VoiceId voice) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (Voice& candidate : voices_) {
        if (candidate.id.value == voice.value && candidate.active && !candidate.stopping) {
            // Smooth 10ms click-free fade-out in mix() while immediately reporting stopped to callers!
            candidate.stopping = true;
            return true;
        }
    }
    return false;
}

namespace {
[[nodiscard]] usize bus_index(AudioBus b) noexcept {
    const usize i = static_cast<usize>(b);
    return i < kAudioBusCount ? i : 0u;
}
} // namespace

void SpatialAudioWorld::set_bus_gain(AudioBus bus, f32 gain) noexcept {
    bus_gain_[bus_index(bus)].store(std::isfinite(gain) ? std::clamp(gain, 0.0f, 2.0f) : 1.0f, std::memory_order_relaxed);
}
f32 SpatialAudioWorld::bus_gain(AudioBus bus) const noexcept { return bus_gain_[bus_index(bus)].load(std::memory_order_relaxed); }
void SpatialAudioWorld::set_bus_muted(AudioBus bus, bool muted) noexcept { bus_muted_[bus_index(bus)].store(muted, std::memory_order_relaxed); }
bool SpatialAudioWorld::bus_muted(AudioBus bus) const noexcept { return bus_muted_[bus_index(bus)].load(std::memory_order_relaxed); }
void SpatialAudioWorld::set_bus_paused(AudioBus bus, bool paused) noexcept { bus_paused_[bus_index(bus)].store(paused, std::memory_order_relaxed); }
bool SpatialAudioWorld::bus_paused(AudioBus bus) const noexcept { return bus_paused_[bus_index(bus)].load(std::memory_order_relaxed); }
f32 SpatialAudioWorld::bus_peak(AudioBus bus) const noexcept { return bus_peak_[bus_index(bus)].load(std::memory_order_relaxed); }

usize SpatialAudioWorld::bus_voice_count(AudioBus bus) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    usize n = 0;
    for (const Voice& v : voices_) {
        if (v.active && !v.stopping && bus_index(v.source.bus) == bus_index(bus)) ++n;
    }
    return n;
}

void SpatialAudioWorld::stop_bus(AudioBus bus) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (Voice& v : voices_) {
        if (bus_index(v.source.bus) == bus_index(bus)) v.stopping = true;
    }
}

void SpatialAudioWorld::stop_all() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (Voice& voice : voices_) voice.stopping = true;
}

void SpatialAudioWorld::mix(std::span<f32> interleaved_stereo, u32 output_sample_rate) {
    rt::DenormalGuard denorm_guard;
    std::fill(interleaved_stereo.begin(), interleaved_stereo.end(), 0.0f);
    const usize frame_count = interleaved_stereo.size() / 2u;
    if (frame_count == 0 || output_sample_rate == 0u) return;

    // Non-blocking try_to_lock inside real-time WASAPI callback prevents priority inversion & audio thread stalls!
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;
    const math::Vec3 right = math::normalize(math::cross(listener_.forward, listener_.up));
    const f32 out_rate = static_cast<f32>(output_sample_rate);
    const f32 m_gain = std::clamp(master_gain_.load(std::memory_order_relaxed), 0.0f, 2.0f);
    const bool use_binaural = binaural_enabled_.load(std::memory_order_relaxed);
    const bool use_lookahead = lookahead_enabled_.load(std::memory_order_relaxed);
    std::array<f32, kAudioBusCount> bus_g{};
    std::array<bool, kAudioBusCount> bus_hold{};
    std::array<f32, kAudioBusCount> bus_pk{};
    for (usize b = 0; b < kAudioBusCount; ++b) {
        bus_g[b] = bus_muted_[b].load(std::memory_order_relaxed) ? 0.0f : bus_gain_[b].load(std::memory_order_relaxed);
        bus_hold[b] = bus_paused_[b].load(std::memory_order_relaxed);
    }

    // Re-initialize sample-rate-aware DSP modules only when sample rate changes (zero steady-state allocs!)
    if (dsp_sr_ != output_sample_rate) {
        if (std::abs(fdn_reverb_.sample_rate() - out_rate) > 1.0f) {
            fdn_reverb_.init(out_rate);
            fdn_reverb_.set_config(fdn_cfg_);
        }
        head_model_.init(out_rate);
        if (std::abs(limiter_.sample_rate() - out_rate) > 1.0f) {
            limiter_.init(out_rate, -0.3f, 1.5f, 70.0f);
        }
        if (std::abs(loudness_.sample_rate() - out_rate) > 1.0f) {
            loudness_.init(out_rate);
        }
        if (eq_cfg_.enabled) {
            eq_low_.design_low_shelf(out_rate, eq_cfg_.low_shelf_hz, eq_cfg_.low_shelf_db);
            eq_high_.design_high_shelf(out_rate, eq_cfg_.high_shelf_hz, eq_cfg_.high_shelf_db);
        }
        dsp_sr_ = output_sample_rate;
    }

    // Pre-allocated scratch reverb send buffers (no per-block heap churn!)
    bool any_reverb = fdn_active_energy_;
    bool rev_cleared = false;
    auto ensure_rev_buf = [&]() {
        if (!rev_cleared) {
            if (rev_scratch_l_.size() < frame_count) rev_scratch_l_.resize(frame_count, 0.0f);
            if (rev_scratch_r_.size() < frame_count) rev_scratch_r_.resize(frame_count, 0.0f);
            std::fill_n(rev_scratch_l_.data(), frame_count, 0.0f);
            std::fill_n(rev_scratch_r_.data(), frame_count, 0.0f);
            rev_cleared = true;
        }
    };

    for (Voice& voice : voices_) {
        if (!voice.active || !voice.clip || voice.clip->frame_count() == 0u) continue;
        const AudioSource& source = voice.source;
        const usize bi = bus_index(source.bus);
        if (bus_hold[bi]) {
            // Paused bus: the voice keeps its place; a voice stopped while paused just ends
            if (voice.stopping) voice.active = false;
            voice.held = true;
            continue;
        }
        if (voice.held) {
            voice.smooth_l = 0.0f; // fade back in from silence (no click)
            voice.smooth_r = 0.0f;
            voice.held = false;
        }
        f32 voice_pk = 0.0f;
        const f32 blend = std::clamp(finite_or(source.spatial_blend, 1.0f), 0.0f, 1.0f);
        const f32 gain_base = std::max(0.0f, finite_or(source.gain, 0.0f)) * bus_g[bi];

        f32 left_pan = 1.0f;
        f32 right_pan = 1.0f;
        f32 attenuation = gain_base;
        f32 doppler_ratio = 1.0f;
        f32 distance = 0.0f;
        f32 rear_cutoff = 20000.0f;
        f32 az_val = 0.0f;
        f32 behind_val = 0.0f;

        if (blend > 0.001f) {
            const math::Vec3 delta = listener_.position - source.position;
            distance = finite_or(math::length(delta), 0.0f);
            const math::Vec3 source_to_listener = distance > 1e-5f ? (delta * (1.0f / distance)) : math::Vec3{0, 0, 1};
            const math::Vec3 listener_to_source = -source_to_listener;
            az_val = std::clamp(math::dot(listener_to_source, right), -1.0f, 1.0f);
            behind_val = std::clamp(-math::dot(listener_to_source, listener_.forward), 0.0f, 1.0f);
            f32 p_l = 1.0f, p_r = 1.0f;
            rt::equal_power_pan(az_val, p_l, p_r);
            left_pan  = math::lerp(1.0f, p_l, blend);
            right_pan = math::lerp(1.0f, p_r, blend);
            const f32 att_3d = source_attenuation(distance, source) * cone_gain(source, source_to_listener);
            attenuation = gain_base * math::lerp(1.0f, att_3d, blend);
            if (!use_binaural && behind_val > 0.05f && blend > 0.25f) {
                rear_cutoff = math::lerp(20000.0f, 6800.0f, behind_val * blend);
            }

            const f32 source_toward_listener = math::dot(source.velocity, source_to_listener);
            const f32 listener_toward_source = math::dot(listener_.velocity, listener_to_source);
            const f32 d_num = std::clamp(kSpeedOfSound + finite_or(listener_toward_source, 0.0f),
                                         kSpeedOfSound * 0.5f, kSpeedOfSound * 1.5f);
            const f32 d_den = std::clamp(kSpeedOfSound - finite_or(source_toward_listener, 0.0f),
                                         kSpeedOfSound * 0.5f, kSpeedOfSound * 1.5f);
            doppler_ratio = math::lerp(1.0f, d_num / d_den, blend);
        }

        const bool voice_binaural = use_binaural && (blend > 0.35f);
        const dsp::BinauralCues b_cues = voice_binaural ? head_model_.cues(az_val, behind_val) : dsp::BinauralCues{};

        const f32 pitch = std::clamp(finite_or(source.pitch, 1.0f), 0.25f, 4.0f);
        const f64 source_step = (static_cast<f64>(voice.clip->sample_rate) / static_cast<f64>(output_sample_rate)) *
                                static_cast<f64>(doppler_ratio * pitch);

        const f32 air_k = std::clamp(finite_or(source.air_absorption, 0.0f), 0.0f, 1.0f);
        const f32 air_cutoff = air_k > 0.001f
            ? std::max(1200.0f, 20000.0f * std::exp(-distance * 0.018f * air_k))
            : 20000.0f;
        const f32 max_cutoff = std::max(20.0f, std::min(20000.0f, out_rate * 0.49f));
        const f32 cutoff = std::clamp(std::min({finite_or(source.low_pass_hz, 20000.0f), air_cutoff, rear_cutoff}), 20.0f, max_cutoff);
        const bool use_lpf = cutoff < 19500.0f;
        const f32 filter_alpha = use_lpf ? (1.0f - std::exp((-2.0f * kPi * cutoff) / out_rate)) : 1.0f;

        const f32 rev_send = std::clamp(finite_or(source.reverb_send, 0.0f), 0.0f, 1.0f);
        if (rev_send > 0.001f) {
            any_reverb = true;
            ensure_rev_buf();
        }
        const f64 clip_size = static_cast<f64>(voice.clip->frame_count());
        const bool stereo_clip = voice.clip->is_stereo();
        const f32 target_gl = voice_binaural ? attenuation : (attenuation * left_pan);
        const f32 target_gr = voice_binaural ? attenuation : (attenuation * right_pan);
        if (!voice.smooth_init) {
            voice.smooth_l = target_gl;
            voice.smooth_r = target_gr;
            voice.smooth_init = true;
        }
        const f32 smooth_a = rt::one_pole(0.004f, out_rate);
        const f32 stop_step = 1.0f / std::max(0.010f * out_rate, 1.0f);

        for (usize frame = 0; frame < frame_count; ++frame) {
            if (!source.looping && voice.cursor >= clip_size) {
                voice.active = false;
                break;
            }
            if (voice.stopping) {
                voice.stop_env -= stop_step;
                if (voice.stop_env <= 0.0f) {
                    voice.stop_env = 0.0f;
                    voice.active = false;
                    break;
                }
            }
            voice.smooth_l += smooth_a * (target_gl - voice.smooth_l);
            voice.smooth_r += smooth_a * (target_gr - voice.smooth_r);
            const f32 gl = voice.smooth_l * voice.stop_env;
            const f32 gr = voice.smooth_r * voice.stop_env;

            f32 raw_l = 0.0f, raw_r = 0.0f;
            sample_clip_stereo(*voice.clip, voice.cursor, source.looping, raw_l, raw_r);
            if (use_lpf) {
                if (!voice.lp_init) {
                    voice.lp_l = raw_l;
                    voice.lp_r = raw_r;
                    voice.lp_init = true;
                } else {
                    voice.lp_l += filter_alpha * (raw_l - voice.lp_l);
                    voice.lp_r += filter_alpha * (raw_r - voice.lp_r);
                }
                raw_l = voice.lp_l;
                raw_r = voice.lp_r;
            }

            f32 out_l, out_r;
            if (voice_binaural) {
                // True Woodworth-Schlosberg Binaural ITD + ILD + Pinna head-shadow spatialization!
                const f32 mono = 0.5f * (raw_l + raw_r);
                f32 bl = 0.0f, br = 0.0f;
                head_model_.process(b_cues, voice.binaural, mono, bl, br);
                out_l = math::lerp(raw_l, bl, blend) * gl;
                out_r = math::lerp(raw_r, br, blend) * gr;
            } else if (stereo_clip && blend > 0.01f) {
                const f32 mono = 0.5f * (raw_l + raw_r);
                out_l = math::lerp(raw_l, mono, blend * 0.65f) * gl;
                out_r = math::lerp(raw_r, mono, blend * 0.65f) * gr;
            } else {
                out_l = raw_l * gl;
                out_r = raw_r * gr;
            }
            interleaved_stereo[frame * 2u] += out_l;
            interleaved_stereo[frame * 2u + 1u] += out_r;
            voice_pk = std::max(voice_pk, std::max(std::abs(out_l), std::abs(out_r)));
            if (rev_send > 0.001f) {
                rev_scratch_l_[frame] += out_l * rev_send;
                rev_scratch_r_[frame] += out_r * rev_send;
            }
            voice.cursor += source_step;
            if (source.looping && voice.cursor >= clip_size) {
                voice.cursor = std::fmod(voice.cursor, clip_size);
            }
        }
        bus_pk[bi] = std::max(bus_pk[bi], voice_pk);
    }
    for (usize b = 0; b < kAudioBusCount; ++b) bus_peak_[b].store(bus_pk[b], std::memory_order_relaxed);
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [](const Voice& voice) { return !voice.active; }),
                  voices_.end());

    // Master 8-Line Hadamard FDN Reverb + Optional EQ + Musical Compressor + Lookahead Limiter + BS.1770 LUFS!
    if (any_reverb) {
        ensure_rev_buf();
    }
    const f32 atk_a = rt::one_pole(0.002f, out_rate);
    const f32 rel_a = rt::one_pole(0.085f, out_rate);
    f32 rev_energy = 0.0f;
    f32 pk_l = 0.0f, pk_r = 0.0f;
    for (usize frame = 0; frame < frame_count; ++frame) {
        f32 l = interleaved_stereo[frame * 2u];
        f32 r = interleaved_stereo[frame * 2u + 1u];
        if (any_reverb) {
            f32 rl = 0.0f, rr = 0.0f;
            fdn_reverb_.process_frame(rev_scratch_l_[frame], rev_scratch_r_[frame], rl, rr);
            l += rl;
            r += rr;
            rev_energy = std::max(rev_energy, std::max(std::abs(rl), std::abs(rr)));
        }
        if (eq_cfg_.enabled) {
            eq_low_.process(l, r);
            eq_high_.process(l, r);
        }
        l *= m_gain;
        r *= m_gain;
        // Transparent Musical Bus Compressor (threshold 0.86, 2.5:1 ratio)
        const f32 lvl = std::max(std::abs(l), std::abs(r));
        const f32 alpha = (lvl > comp_env_) ? atk_a : rel_a;
        comp_env_ += alpha * (lvl - comp_env_);
        f32 comp_g = 1.0f;
        if (comp_env_ > 0.86f) {
            const f32 over = comp_env_ - 0.86f;
            comp_g = (0.86f + over * 0.40f) / comp_env_;
        }
        l *= comp_g;
        r *= comp_g;

        if (use_lookahead) {
            limiter_.process(l, r);
        } else {
            auto soft_ceil = [](f32 x) noexcept -> f32 {
                const f32 ax = std::abs(x);
                if (ax <= 0.90f) return x;
                const f32 shaped = 0.90f + 0.085f * rt::fast_tanh((ax - 0.90f) * 11.0f);
                return x >= 0.0f ? shaped : -shaped;
            };
            l = soft_ceil(l);
            r = soft_ceil(r);
        }
        interleaved_stereo[frame * 2u] = l;
        interleaved_stereo[frame * 2u + 1u] = r;
        pk_l = std::max(pk_l, std::abs(l));
        pk_r = std::max(pk_r, std::abs(r));
        if (use_lookahead) {
            loudness_.tick(l, r);
        }
    }
    if (use_lookahead) {
        loudness_.end_block();
        lufs_m_.store(loudness_.momentary(), std::memory_order_relaxed);
        true_peak_db_.store(loudness_.true_peak_db(), std::memory_order_relaxed);
        limiter_gr_db_.store(limiter_.gain_reduction_db(), std::memory_order_relaxed);
    }
    fdn_active_energy_ = any_reverb && (rev_energy > 1e-4f);
    peak_l_.store(pk_l, std::memory_order_relaxed);
    peak_r_.store(pk_r, std::memory_order_relaxed);
}

usize SpatialAudioWorld::active_voice_count() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    usize count = 0;
    for (const Voice& voice : voices_) {
        if (voice.active && !voice.stopping) ++count;
    }
    return count;
}

} // namespace nova::audio
