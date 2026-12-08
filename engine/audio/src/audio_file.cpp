#include "nova/audio/audio_file.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>

namespace nova::audio {

#if defined(NOVA_AUDIO_HAS_VORBIS)
// ogg_vorbis.cpp (compiled with stb_vorbis). Returns per-channel float frames via callback-free buffers.
bool decode_ogg_vorbis_planar(std::span<const u8> bytes, u32& out_rate, std::vector<std::vector<f32>>& out_channels,
                              std::string* error);
#endif

namespace {

void set_error(std::string* error, std::string msg) {
    if (error) *error = std::move(msg);
}

[[nodiscard]] u16 rd16(const u8* p) noexcept { return static_cast<u16>(p[0] | (p[1] << 8)); }
[[nodiscard]] u32 rd32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}

// Folds N planar channels into a mono or stereo clip. WAV and Vorbis use different channel orders.
std::shared_ptr<AudioClip> build_clip(u32 rate, const std::vector<std::vector<f32>>& ch, bool vorbis_order) {
    auto clip = std::make_shared<AudioClip>();
    clip->sample_rate = rate;
    const usize n = ch.empty() ? 0u : ch[0].size();
    const usize nc = ch.size();
    if (nc == 1u) {
        clip->channels = 1u;
        clip->mono_samples = ch[0];
        return clip;
    }
    clip->channels = 2u;
    clip->stereo_samples.assign(n * 2u, 0.0f);
    // Per-channel (left, right) weights for the fold-down.
    std::vector<std::pair<f32, f32>> w(nc, {0.5f, 0.5f});
    constexpr f32 k = 0.70710678f;
    if (nc == 2u) {
        w = {{1.0f, 0.0f}, {0.0f, 1.0f}};
    } else if (vorbis_order) {
        // Vorbis I mapping: 3 = L C R, 4 = FL FR RL RR, 5 = FL C FR RL RR, 6 = + LFE, 7 / 8 = + side / rear
        switch (nc) {
            case 3: w = {{1.0f, 0.0f}, {k, k}, {0.0f, 1.0f}}; break;
            case 4: w = {{1.0f, 0.0f}, {0.0f, 1.0f}, {k, 0.0f}, {0.0f, k}}; break;
            case 5: w = {{1.0f, 0.0f}, {k, k}, {0.0f, 1.0f}, {k, 0.0f}, {0.0f, k}}; break;
            case 6: w = {{1.0f, 0.0f}, {k, k}, {0.0f, 1.0f}, {k, 0.0f}, {0.0f, k}, {0.0f, 0.0f}}; break;
            case 7: w = {{1.0f, 0.0f}, {k, k}, {0.0f, 1.0f}, {k, 0.0f}, {0.0f, k}, {k * k, k * k}, {0.0f, 0.0f}}; break;
            case 8: w = {{1.0f, 0.0f}, {k, k}, {0.0f, 1.0f}, {k, 0.0f}, {0.0f, k}, {k, 0.0f}, {0.0f, k}, {0.0f, 0.0f}}; break;
            default: break;
        }
    } else {
        // WAV / WAVE_FORMAT_EXTENSIBLE default order: FL FR FC LFE BL BR SL SR
        const std::pair<f32, f32> table[8] = {{1.0f, 0.0f}, {0.0f, 1.0f}, {k, k}, {0.0f, 0.0f}, {k, 0.0f}, {0.0f, k}, {k, 0.0f}, {0.0f, k}};
        for (usize c = 0; c < nc && c < 8u; ++c) w[c] = table[c];
    }
    f32 sum_l = 0.0f, sum_r = 0.0f;
    for (const auto& [l, r] : w) {
        sum_l += l;
        sum_r += r;
    }
    const f32 norm = 1.0f / std::max({sum_l, sum_r, 1.0f});
    for (usize i = 0; i < n; ++i) {
        f32 l = 0.0f, r = 0.0f;
        for (usize c = 0; c < nc; ++c) {
            const f32 s = i < ch[c].size() ? ch[c][i] : 0.0f;
            l += s * w[c].first;
            r += s * w[c].second;
        }
        clip->stereo_samples[i * 2u] = l * norm;
        clip->stereo_samples[i * 2u + 1u] = r * norm;
    }
    return clip;
}

} // namespace

AudioFileFormat detect_audio_format(std::span<const u8> b) noexcept {
    if (b.size() >= 12 && std::memcmp(b.data(), "RIFF", 4) == 0 && std::memcmp(b.data() + 8, "WAVE", 4) == 0) {
        return AudioFileFormat::Wav;
    }
    if (b.size() >= 4 && std::memcmp(b.data(), "OggS", 4) == 0) return AudioFileFormat::Ogg;
    return AudioFileFormat::Unknown;
}

bool is_supported_audio_extension(const std::filesystem::path& path) {
    std::string e = path.extension().string();
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e == ".wav" || e == ".wave" || (e == ".ogg" && ogg_vorbis_supported());
}

bool ogg_vorbis_supported() noexcept {
#if defined(NOVA_AUDIO_HAS_VORBIS)
    return true;
#else
    return false;
#endif
}

std::shared_ptr<AudioClip> decode_wav(std::span<const u8> b, std::string* error) {
    if (detect_audio_format(b) != AudioFileFormat::Wav) {
        set_error(error, "not a RIFF/WAVE file");
        return nullptr;
    }
    u16 fmt = 0, channels = 0, bits = 0, block_align = 0;
    u32 rate = 0;
    const u8* data = nullptr;
    usize data_size = 0;
    usize pos = 12;
    while (pos + 8 <= b.size()) {
        const u8* c = b.data() + pos;
        const u32 sz = rd32(c + 4);
        const usize body = pos + 8;
        const usize avail = b.size() - body;
        if (std::memcmp(c, "fmt ", 4) == 0 && sz >= 16 && avail >= 16) {
            fmt = rd16(b.data() + body);
            channels = rd16(b.data() + body + 2);
            rate = rd32(b.data() + body + 4);
            block_align = rd16(b.data() + body + 12);
            bits = rd16(b.data() + body + 14);
            if (fmt == 0xFFFEu && sz >= 40 && avail >= 40) fmt = rd16(b.data() + body + 24); // SubFormat GUID
        } else if (std::memcmp(c, "data", 4) == 0) {
            data = b.data() + body;
            data_size = std::min<usize>(sz, avail); // tolerate truncated / streaming-written files
            break;
        }
        pos = body + sz + (sz & 1u);
    }
    if (channels == 0 || rate == 0 || data == nullptr) {
        set_error(error, "WAV has no fmt/data chunk");
        return nullptr;
    }
    const bool is_pcm = fmt == 1u, is_float = fmt == 3u;
    const bool ok_bits = (is_pcm && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) ||
                         (is_float && (bits == 32 || bits == 64));
    if (!ok_bits) {
        set_error(error, "unsupported WAV encoding (format " + std::to_string(fmt) + ", " + std::to_string(bits) +
                             "-bit); use PCM or float");
        return nullptr;
    }
    const usize bps = bits / 8u;
    const usize frame_bytes = std::max<usize>(block_align, bps * channels);
    const usize frames = data_size / frame_bytes;
    std::vector<std::vector<f32>> ch(channels, std::vector<f32>(frames));
    for (usize i = 0; i < frames; ++i) {
        const u8* f = data + i * frame_bytes;
        for (usize c = 0; c < channels; ++c) {
            const u8* s = f + c * bps;
            f32 v = 0.0f;
            if (is_float) {
                if (bits == 32) {
                    f32 x;
                    std::memcpy(&x, s, 4);
                    v = x;
                } else {
                    f64 x;
                    std::memcpy(&x, s, 8);
                    v = static_cast<f32>(x);
                }
            } else if (bits == 8) {
                v = (static_cast<f32>(s[0]) - 128.0f) / 128.0f;
            } else if (bits == 16) {
                v = static_cast<f32>(static_cast<i16>(rd16(s))) / 32768.0f;
            } else if (bits == 24) {
                i32 x = static_cast<i32>(static_cast<u32>(s[0]) | (static_cast<u32>(s[1]) << 8) | (static_cast<u32>(s[2]) << 16));
                if (x & 0x800000) x -= 0x1000000;
                v = static_cast<f32>(x) / 8388608.0f;
            } else {
                v = static_cast<f32>(static_cast<f64>(static_cast<i32>(rd32(s))) / 2147483648.0);
            }
            ch[c][i] = std::isfinite(v) ? std::clamp(v, -4.0f, 4.0f) : 0.0f;
        }
    }
    if (frames == 0) {
        set_error(error, "WAV has no samples");
        return nullptr;
    }
    return build_clip(rate, ch, false);
}

std::shared_ptr<AudioClip> decode_ogg(std::span<const u8> bytes, std::string* error) {
#if defined(NOVA_AUDIO_HAS_VORBIS)
    if (detect_audio_format(bytes) != AudioFileFormat::Ogg) {
        set_error(error, "not an Ogg file");
        return nullptr;
    }
    u32 rate = 0;
    std::vector<std::vector<f32>> ch;
    if (!decode_ogg_vorbis_planar(bytes, rate, ch, error)) return nullptr;
    if (ch.empty() || ch[0].empty() || rate == 0) {
        set_error(error, "Ogg Vorbis file has no samples");
        return nullptr;
    }
    return build_clip(rate, ch, true);
#else
    (void)bytes;
    set_error(error, "this build has no Ogg Vorbis decoder");
    return nullptr;
#endif
}

std::shared_ptr<AudioClip> decode_audio(std::span<const u8> bytes, std::string* error) {
    switch (detect_audio_format(bytes)) {
        case AudioFileFormat::Wav: return decode_wav(bytes, error);
        case AudioFileFormat::Ogg: return decode_ogg(bytes, error);
        default: set_error(error, "unknown audio format (expected .wav or .ogg)"); return nullptr;
    }
}

std::shared_ptr<AudioClip> load_audio_file(const std::filesystem::path& path, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        set_error(error, "cannot open " + path.string());
        return nullptr;
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return decode_audio(bytes, error);
}

std::vector<u8> encode_wav16(const AudioClip& clip) {
    const bool st = clip.is_stereo();
    const u16 nc = st ? 2u : 1u;
    const usize frames = clip.frame_count();
    const u32 data_bytes = static_cast<u32>(frames * nc * 2u);
    std::vector<u8> out;
    out.reserve(44u + data_bytes);
    auto put = [&](const void* p, usize n) {
        const u8* c = static_cast<const u8*>(p);
        out.insert(out.end(), c, c + n);
    };
    auto put32 = [&](u32 v) { put(&v, 4); };
    auto put16 = [&](u16 v) { put(&v, 2); };
    put("RIFF", 4);
    put32(36u + data_bytes);
    put("WAVEfmt ", 8);
    put32(16u);
    put16(1u);
    put16(nc);
    put32(clip.sample_rate);
    put32(clip.sample_rate * nc * 2u);
    put16(static_cast<u16>(nc * 2u));
    put16(16u);
    put("data", 4);
    put32(data_bytes);
    const std::vector<f32>& src = st ? clip.stereo_samples : clip.mono_samples;
    for (usize i = 0; i < frames * nc; ++i) {
        const f32 v = std::clamp(i < src.size() ? src[i] : 0.0f, -1.0f, 1.0f);
        put16(static_cast<u16>(static_cast<i16>(std::lround(v * 32767.0f))));
    }
    return out;
}

f32 clip_duration_seconds(const AudioClip& clip) noexcept {
    if (clip.sample_rate == 0u) return 0.0f;
    return static_cast<f32>(clip.frame_count()) / static_cast<f32>(clip.sample_rate);
}

} // namespace nova::audio
