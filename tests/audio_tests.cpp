#include <doctest/doctest.h>

#include "nova/audio/audio_file.hpp"
#include "nova/audio/spatial_audio.hpp"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <vector>

TEST_CASE("spatial audio mixes a centered mono voice to both channels") {
    auto clip = std::make_shared<nova::audio::AudioClip>();
    clip->sample_rate = 48000;
    clip->mono_samples.assign(64, 1.0f);
    nova::audio::SpatialAudioWorld audio;
    nova::audio::AudioListener listener;
    listener.position = {0.0f, 0.0f, 0.0f};
    audio.set_listener(listener);

    nova::audio::AudioSource source;
    source.position = {0.0f, 0.0f, -1.0f};
    const nova::audio::VoiceId voice = audio.play(clip, source);
    REQUIRE(voice.valid());
    std::vector<nova::f32> output(8, 0.0f);
    audio.mix(output, 48000);

    CHECK(output[0] > 0.5f);
    CHECK(output[1] > 0.5f);
    CHECK(output[0] == doctest::Approx(output[1]));
    CHECK(audio.active_voice_count() == 1);
}

TEST_CASE("spatial audio rejects invalid clips and stops voices") {
    nova::audio::SpatialAudioWorld audio;
    CHECK_FALSE(audio.play(nullptr).valid());
    auto clip = std::make_shared<nova::audio::AudioClip>();
    clip->sample_rate = 48000;
    clip->mono_samples.assign(8, 0.25f);
    const auto voice = audio.play(clip);
    REQUIRE(voice.valid());
    CHECK(audio.stop(voice));
    CHECK(audio.active_voice_count() == 0);
}

// ---------------------------------------------------------------------------------------------------------------
// Phase I.1: audio files (WAV variants, Ogg Vorbis) and mixer buses
// ---------------------------------------------------------------------------------------------------------------
namespace {

using nova::f32;
using nova::u8;
using nova::u16;
using nova::u32;
using nova::usize;

// Minimal WAV writer for any PCM / float layout (fmt tag 1 = PCM, 3 = float, 0xFFFE = extensible)
std::vector<u8> make_wav(u16 fmt, u16 channels, u32 rate, u16 bits, const std::vector<std::vector<double>>& ch) {
    std::vector<u8> d;
    const usize frames = ch.empty() ? 0 : ch[0].size();
    for (usize i = 0; i < frames; ++i) {
        for (usize c = 0; c < channels; ++c) {
            const double v = ch[c][i];
            const u16 real_fmt = fmt;
            if (real_fmt == 3u || (fmt == 0xFFFEu && bits == 32 && false)) {
                if (bits == 32) {
                    const float x = static_cast<float>(v);
                    const u8* p = reinterpret_cast<const u8*>(&x);
                    d.insert(d.end(), p, p + 4);
                } else {
                    const double x = v;
                    const u8* p = reinterpret_cast<const u8*>(&x);
                    d.insert(d.end(), p, p + 8);
                }
            } else if (bits == 8) {
                d.push_back(static_cast<u8>(std::lround(v * 127.0 + 128.0)));
            } else if (bits == 16) {
                const auto x = static_cast<int16_t>(std::lround(v * 32767.0));
                const u8* p = reinterpret_cast<const u8*>(&x);
                d.insert(d.end(), p, p + 2);
            } else if (bits == 24) {
                const auto x = static_cast<int32_t>(std::lround(v * 8388607.0));
                d.push_back(static_cast<u8>(x & 0xFF));
                d.push_back(static_cast<u8>((x >> 8) & 0xFF));
                d.push_back(static_cast<u8>((x >> 16) & 0xFF));
            } else {
                const auto x = static_cast<int32_t>(std::llround(v * 2147483647.0));
                const u8* p = reinterpret_cast<const u8*>(&x);
                d.insert(d.end(), p, p + 4);
            }
        }
    }
    std::vector<u8> out;
    auto put = [&](const void* p, usize n) { out.insert(out.end(), static_cast<const u8*>(p), static_cast<const u8*>(p) + n); };
    auto p32 = [&](u32 v) { put(&v, 4); };
    auto p16 = [&](u16 v) { put(&v, 2); };
    const bool ext = fmt == 0xFFFEu;
    const u32 fmt_size = ext ? 40u : 16u;
    put("RIFF", 4);
    p32(4u + 8u + fmt_size + 8u + 12u + 8u + static_cast<u32>(d.size()));
    put("WAVE", 4);
    put("fmt ", 4);
    p32(fmt_size);
    p16(fmt);
    p16(channels);
    p32(rate);
    p32(rate * channels * bits / 8u);
    p16(static_cast<u16>(channels * bits / 8u));
    p16(bits);
    if (ext) {
        p16(22u);
        p16(bits);
        p32(0u);
        p16(1u); // SubFormat = PCM
        const u8 guid_tail[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
        put(guid_tail, 14);
    }
    put("LIST", 4); // unrelated chunk the reader must skip
    p32(4u);
    put("INFO", 4);
    put("data", 4);
    p32(static_cast<u32>(d.size()));
    put(d.data(), d.size());
    return out;
}

std::vector<double> ramp(usize n, double a, double b) {
    std::vector<double> v(n);
    for (usize i = 0; i < n; ++i) v[i] = a + (b - a) * static_cast<double>(i) / static_cast<double>(n - 1);
    return v;
}

// Average zero-crossing frequency of one channel
double crossing_hz(const std::vector<f32>& x, usize stride, usize offset, u32 rate) {
    usize n = 0, first = 0, last = 0;
    for (usize i = offset + stride; i < x.size(); i += stride) {
        if ((x[i - stride] < 0.0f) != (x[i] < 0.0f)) {
            if (n == 0) first = i / stride;
            last = i / stride;
            ++n;
        }
    }
    if (n < 3) return 0.0;
    return 0.5 * static_cast<double>(n - 1) * rate / static_cast<double>(last - first);
}

std::shared_ptr<nova::audio::AudioClip> const_clip(f32 value, usize frames = 4096) {
    auto c = std::make_shared<nova::audio::AudioClip>();
    c->sample_rate = 48000;
    c->mono_samples.assign(frames, value);
    return c;
}

nova::audio::AudioSource flat_source(nova::audio::AudioBus bus, bool loop = true) {
    nova::audio::AudioSource s{};
    s.spatial_blend = 0.0f;
    s.bus = bus;
    s.looping = loop;
    return s;
}

f32 mix_level(nova::audio::SpatialAudioWorld& w, usize frames = 512) {
    std::vector<f32> out(frames * 2, 0.0f);
    w.mix(out, 48000);
    return std::abs(out[out.size() - 2]);
}

} // namespace

TEST_CASE("WAV decoder reads 8 / 16 / 24 / 32-bit PCM, float32 / float64 and WAVE_FORMAT_EXTENSIBLE") {
    using namespace nova::audio;
    struct Case { u16 fmt; u16 bits; double tol; const char* name; };
    const Case cases[] = {{1, 8, 1.0 / 100.0, "pcm8"}, {1, 16, 1e-4, "pcm16"}, {1, 24, 1e-6, "pcm24"},
                          {1, 32, 1e-6, "pcm32"},  {3, 32, 1e-6, "float32"}, {3, 64, 1e-6, "float64"},
                          {0xFFFE, 16, 1e-4, "extensible16"}};
    for (const Case& c : cases) {
        CAPTURE(c.name);
        const auto l = ramp(200, -0.9, 0.9), r = ramp(200, 0.5, -0.5);
        const auto bytes = make_wav(c.fmt, 2, 44100, c.bits, {l, r});
        CHECK(detect_audio_format(bytes) == AudioFileFormat::Wav);
        std::string err;
        const auto clip = decode_audio(bytes, &err);
        REQUIRE_MESSAGE(clip, err);
        CHECK(clip->sample_rate == 44100u);
        REQUIRE(clip->is_stereo());
        REQUIRE(clip->frame_count() == 200u);
        CHECK(clip->stereo_samples[0] == doctest::Approx(-0.9).epsilon(c.tol * 2.0 + 1e-3));
        CHECK(clip->stereo_samples[1] == doctest::Approx(0.5).epsilon(c.tol * 2.0 + 1e-3));
        CHECK(clip->stereo_samples[398] == doctest::Approx(0.9).epsilon(c.tol * 2.0 + 1e-3));
        CHECK(clip->stereo_samples[399] == doctest::Approx(-0.5).epsilon(c.tol * 2.0 + 1e-3));
    }
}

TEST_CASE("WAV decoder: mono, 5.1 fold-down, round trip and rejected files") {
    using namespace nova::audio;
    {
        const auto clip = decode_wav(make_wav(1, 1, 22050, 16, {ramp(64, 0.0, 0.5)}));
        REQUIRE(clip);
        CHECK_FALSE(clip->is_stereo());
        CHECK(clip->frame_count() == 64u);
        CHECK(clip_duration_seconds(*clip) == doctest::Approx(64.0 / 22050.0));
    }
    {
        // 5.1: only FL carries signal -> left only; only FC -> centred equally
        std::vector<std::vector<double>> ch(6, std::vector<double>(32, 0.0));
        ch[0].assign(32, 0.5);
        auto clip = decode_wav(make_wav(1, 6, 48000, 16, ch));
        REQUIRE(clip);
        REQUIRE(clip->is_stereo());
        CHECK(clip->stereo_samples[0] > 0.1f);
        CHECK(clip->stereo_samples[1] == doctest::Approx(0.0f));
        ch[0].assign(32, 0.0);
        ch[2].assign(32, 0.5);
        clip = decode_wav(make_wav(1, 6, 48000, 16, ch));
        REQUIRE(clip);
        CHECK(clip->stereo_samples[0] == doctest::Approx(clip->stereo_samples[1]));
        CHECK(clip->stereo_samples[0] > 0.05f);
    }
    {
        const auto src = decode_wav(make_wav(1, 2, 32000, 16, {ramp(100, -0.25, 0.75), ramp(100, 0.1, -0.1)}));
        REQUIRE(src);
        const auto back = decode_wav(encode_wav16(*src));
        REQUIRE(back);
        CHECK(back->sample_rate == 32000u);
        CHECK(back->frame_count() == 100u);
        CHECK(back->stereo_samples[198] == doctest::Approx(src->stereo_samples[198]).epsilon(1e-3));
    }
    std::string err;
    const std::vector<u8> junk = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
    CHECK_FALSE(decode_wav(junk, &err));
    CHECK_FALSE(err.empty());
    CHECK_FALSE(decode_audio(std::vector<u8>{1, 2, 3, 4, 5}, &err));
    CHECK_FALSE(decode_wav(make_wav(2, 1, 8000, 4, {ramp(8, 0, 1)}), &err)); // ADPCM: not supported
    CHECK(err.find("unsupported") != std::string::npos);
    CHECK(is_supported_audio_extension("a/b/Shot.WAV"));
    CHECK_FALSE(is_supported_audio_extension("a/b/music.mp3"));
}

TEST_CASE("Ogg Vorbis decoder (stb_vorbis) decodes stereo and mono fixtures at the right pitch") {
    using namespace nova::audio;
    if (!ogg_vorbis_supported()) {
        MESSAGE("Ogg Vorbis not compiled into this build");
        return;
    }
    const std::filesystem::path dir = std::filesystem::path(NOVA_TEST_FIXTURE_DIR) / "audio";
    CHECK(is_supported_audio_extension(dir / "x.OGG"));
    std::string err;
    const auto st = load_audio_file(dir / "tone_stereo_440_880.ogg", &err);
    REQUIRE_MESSAGE(st, err);
    CHECK(st->sample_rate == 44100u);
    REQUIRE(st->is_stereo());
    CHECK(clip_duration_seconds(*st) == doctest::Approx(0.25).epsilon(0.03));
    CHECK(crossing_hz(st->stereo_samples, 2, 0, 44100) == doctest::Approx(440.0).epsilon(0.02));
    CHECK(crossing_hz(st->stereo_samples, 2, 1, 44100) == doctest::Approx(880.0).epsilon(0.02));

    const auto mono = load_audio_file(dir / "tone_mono_1k_22k.ogg", &err);
    REQUIRE_MESSAGE(mono, err);
    CHECK(mono->sample_rate == 22050u);
    CHECK_FALSE(mono->is_stereo());
    CHECK(crossing_hz(mono->mono_samples, 1, 0, 22050) == doctest::Approx(1000.0).epsilon(0.02));

    std::vector<u8> broken = {'O', 'g', 'g', 'S', 0, 2, 0, 0, 0, 0};
    CHECK_FALSE(decode_audio(broken, &err));
    CHECK_FALSE(load_audio_file(dir / "missing.ogg", &err));
}

TEST_CASE("Mixer buses: per-bus volume, mute, pause / resume in place, peaks and stop_bus") {
    using namespace nova::audio;
    AudioBus b{};
    CHECK(parse_audio_bus("Music", b));
    CHECK(b == AudioBus::Music);
    CHECK(parse_audio_bus("dialogue", b));
    CHECK(b == AudioBus::Voice);
    CHECK(parse_audio_bus("UI", b));
    CHECK(b == AudioBus::Ui);
    CHECK(parse_audio_bus("ambience", b));
    CHECK(b == AudioBus::Ambient);
    CHECK_FALSE(parse_audio_bus("banana", b));
    CHECK(std::string(audio_bus_name(AudioBus::Sfx)) == "sfx");

    SpatialAudioWorld w;
    (void)w.play(const_clip(0.2f), flat_source(AudioBus::Music));
    const f32 full = mix_level(w);
    CHECK(full == doctest::Approx(0.2f).epsilon(0.02));
    CHECK(w.bus_peak(AudioBus::Music) == doctest::Approx(0.2f).epsilon(0.02));
    CHECK(w.bus_peak(AudioBus::Sfx) == 0.0f);
    CHECK(w.bus_voice_count(AudioBus::Music) == 1u);

    w.set_bus_gain(AudioBus::Music, 0.5f);
    (void)mix_level(w, 2048); // smoothing settles
    CHECK(mix_level(w) == doctest::Approx(0.1f).epsilon(0.03));
    w.set_bus_gain(AudioBus::Sfx, 0.0f); // other bus does not matter
    CHECK(mix_level(w) == doctest::Approx(0.1f).epsilon(0.03));

    w.set_bus_muted(AudioBus::Music, true);
    (void)mix_level(w, 2048);
    CHECK(mix_level(w) < 1e-4f);
    w.set_bus_muted(AudioBus::Music, false);
    (void)mix_level(w, 2048);
    CHECK(mix_level(w) == doctest::Approx(0.1f).epsilon(0.03));

    // Pause: a one-shot keeps its place and finishes only after resume
    SpatialAudioWorld p;
    auto shot = const_clip(0.3f, 1500);
    (void)p.play(shot, flat_source(AudioBus::Sfx, false));
    (void)p.play(const_clip(0.1f), flat_source(AudioBus::Ui));
    (void)mix_level(p, 1000);             // 1000 of 1500 frames played
    p.set_bus_paused(AudioBus::Sfx, true);
    for (int i = 0; i < 10; ++i) (void)mix_level(p, 1000);
    CHECK(p.bus_voice_count(AudioBus::Sfx) == 1u); // still there, frozen
    CHECK(p.bus_peak(AudioBus::Sfx) == 0.0f);
    CHECK(p.bus_peak(AudioBus::Ui) > 0.05f);        // the UI bus keeps playing during pause
    p.set_bus_paused(AudioBus::Sfx, false);
    std::vector<f32> out(2 * 1000, 0.0f);
    p.mix(out, 48000);
    CHECK(std::abs(out[0]) < 0.11f + 0.01f);       // fades back in, no click at the first sample
    CHECK(p.bus_peak(AudioBus::Sfx) > 0.2f);
    p.mix(out, 48000);
    CHECK(p.bus_voice_count(AudioBus::Sfx) == 0u); // the remaining 500 frames played, then it ended

    // stop_bus only stops that bus; stopping while paused ends the voice too
    SpatialAudioWorld s;
    (void)s.play(const_clip(0.1f), flat_source(AudioBus::Ambient));
    (void)s.play(const_clip(0.1f), flat_source(AudioBus::Music));
    s.stop_bus(AudioBus::Ambient);
    (void)mix_level(s, 2048);
    CHECK(s.bus_voice_count(AudioBus::Ambient) == 0u);
    CHECK(s.bus_voice_count(AudioBus::Music) == 1u);
    s.set_bus_paused(AudioBus::Music, true);
    s.stop_bus(AudioBus::Music);
    (void)mix_level(s, 64);
    CHECK(s.active_voice_count() == 0u);
}
