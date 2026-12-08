// Ogg Vorbis decoding through stb_vorbis (public domain / MIT), compiled into nova_audio when stb is available.
#include "nova/core/types.hpp"

#include <span>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wuseless-cast"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include <stb_vorbis.c>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
// stb_vorbis.c leaks short macro names (L, C, R) into the translation unit
#undef L
#undef C
#undef R

namespace nova::audio {

bool decode_ogg_vorbis_planar(std::span<const u8> bytes, u32& out_rate, std::vector<std::vector<f32>>& out_channels,
                              std::string* error) {
    if (bytes.size() > static_cast<usize>(0x7FFFFFFF)) {
        if (error) *error = "Ogg file too large";
        return false;
    }
    int err = 0;
    stb_vorbis* v = stb_vorbis_open_memory(bytes.data(), static_cast<int>(bytes.size()), &err, nullptr);
    if (v == nullptr) {
        if (error) *error = "invalid Ogg Vorbis stream (stb_vorbis error " + std::to_string(err) + ")";
        return false;
    }
    const stb_vorbis_info info = stb_vorbis_get_info(v);
    if (info.channels <= 0 || info.sample_rate == 0) {
        stb_vorbis_close(v);
        if (error) *error = "Ogg Vorbis stream has no channels";
        return false;
    }
    out_rate = info.sample_rate;
    out_channels.assign(static_cast<usize>(info.channels), {});
    const unsigned int total = stb_vorbis_stream_length_in_samples(v);
    if (total > 0u) {
        for (auto& c : out_channels) c.reserve(total);
    }
    for (;;) {
        int nch = 0;
        float** out = nullptr;
        const int n = stb_vorbis_get_frame_float(v, &nch, &out);
        if (n <= 0) break;
        for (int c = 0; c < nch && c < info.channels; ++c) {
            auto& dst = out_channels[static_cast<usize>(c)];
            dst.insert(dst.end(), out[c], out[c] + n);
        }
    }
    stb_vorbis_close(v);
    return !out_channels.empty() && !out_channels[0].empty();
}

} // namespace nova::audio
