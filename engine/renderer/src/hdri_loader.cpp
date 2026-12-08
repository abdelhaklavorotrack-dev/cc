#include "nova/renderer/hdri_loader.hpp"

#include "nova/core/log.hpp"

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>

namespace nova::renderer {
namespace {

std::string lower_ext(const std::filesystem::path& path) {
    std::string ext;
    try {
        const auto u8 = path.extension().u8string();
        ext.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
    } catch (...) {
        return {};
    }
    for (char& c : ext) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return ext;
}

bool read_file_bytes(const std::filesystem::path& path, std::vector<u8>& out, std::string* err) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        if (err) *err = "Cannot open HDRI file";
        return false;
    }
    const auto end_pos = f.tellg();
    if (end_pos <= 0) {
        if (err) *err = "HDRI file is empty";
        return false;
    }
    const usize sz = static_cast<usize>(end_pos);
    if (sz > (3072ull << 20)) {
        if (err) *err = "HDRI file exceeds 3 GB limit";
        return false;
    }
    out.resize(sz);
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz))) {
        if (err) *err = "Failed reading HDRI file bytes";
        return false;
    }
    return true;
}

// Exact IEEE 754 Half-Float (FP16) <-> Float32 conversion (zero UB, handles subnormals/infs/NaNs cleanly)
f32 half_to_float(u16 h) noexcept {
    const u32 sign = static_cast<u32>(h & 0x8000u) << 16u;
    const u32 exp = (h >> 10u) & 0x1Fu;
    const u32 mant = h & 0x03FFu;
    u32 bits = 0;
    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            u32 m = mant;
            u32 e = 127u - 14u;
            while ((m & 0x0400u) == 0u) {
                m <<= 1u;
                --e;
            }
            m &= 0x03FFu;
            bits = sign | (e << 23u) | (m << 13u);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (mant << 13u);
    } else {
        bits = sign | ((exp + (127u - 15u)) << 23u) | (mant << 13u);
    }
    return std::bit_cast<f32>(bits);
}

u16 float_to_half(f32 val) noexcept {
    if (!std::isfinite(val)) {
        val = (val > 0.0f) ? 65000.0f : 0.0f;
    }
    val = std::clamp(val, -65000.0f, 65000.0f);
    const u32 bits = std::bit_cast<u32>(val);
    const u32 sign = (bits >> 16u) & 0x8000u;
    const i32 exp = static_cast<i32>((bits >> 23u) & 0xFFu) - 127 + 15;
    const u32 mant = bits & 0x007FFFFFu;
    if (exp <= 0) {
        if (exp < -10) return static_cast<u16>(sign);
        const u32 m = (mant | 0x00800000u) >> static_cast<u32>(1 - exp);
        return static_cast<u16>(sign | ((m + 0x00001000u) >> 13u));
    }
    if (exp >= 31) {
        return static_cast<u16>(sign | 0x7BFFu); // max finite half (65504)
    }
    return static_cast<u16>(sign | (static_cast<u32>(exp) << 10u) | ((mant + 0x00001000u) >> 13u));
}

u16 read_u16_le(const u8* p) noexcept {
    return static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8u);
}

u32 read_u32_le(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8u) |
           (static_cast<u32>(p[2]) << 16u) | (static_cast<u32>(p[3]) << 24u);
}

i32 read_i32_le(const u8* p) noexcept {
    return static_cast<i32>(read_u32_le(p));
}

u64 read_u64_le(const u8* p) noexcept {
    return static_cast<u64>(read_u32_le(p)) | (static_cast<u64>(read_u32_le(p + 4)) << 32u);
}

f32 read_f32_le(const u8* p) noexcept {
    return std::bit_cast<f32>(read_u32_le(p));
}

f32 read_f32_be(const u8* p) noexcept {
    const u32 v = (static_cast<u32>(p[0]) << 24u) | (static_cast<u32>(p[1]) << 16u) |
                  (static_cast<u32>(p[2]) << 8u) | static_cast<u32>(p[3]);
    return std::bit_cast<f32>(v);
}

// =========================================================================
// 1. OpenEXR (.exr) Native Decoder
// Supports: Scanline & Tiled, HALF/FLOAT/UINT, RGB/RGBA/Y,
//           NONE (0), RLE (1), ZIPS (2), ZIP (3), PIZ (4), PXR24 (5)
// =========================================================================

struct ExrChannel {
    std::string name;
    i32 pixel_type = 1; // 0 = UINT, 1 = HALF, 2 = FLOAT
    i32 x_sampling = 1;
    i32 y_sampling = 1;
    u32 byte_size = 2;
    i32 target_rgba = -1; // 0=R, 1=G, 2=B, 3=A, 4=Y (gray)
};

void exr_unpredict_and_deinterleave(std::vector<u8>& raw) {
    const usize n = raw.size();
    if (n <= 1) return;
    for (usize i = 1; i < n; ++i) {
        const u32 d = static_cast<u32>(raw[i - 1]) + static_cast<u32>(raw[i]) - 128u;
        raw[i] = static_cast<u8>(d & 0xFFu);
    }
    std::vector<u8> out(n);
    const usize half = (n + 1u) >> 1u;
    const u8* t1 = raw.data();
    const u8* t2 = raw.data() + half;
    usize i = 0;
    while (i < n) {
        out[i++] = *t1++;
        if (i < n) out[i++] = *t2++;
    }
    raw.swap(out);
}

bool exr_decompress_rle(const u8* src, usize src_len, std::vector<u8>& dst, usize expected) {
    dst.clear();
    dst.reserve(expected);
    usize p = 0;
    while (p < src_len && dst.size() < expected) {
        const i8 cnt = static_cast<i8>(src[p++]);
        if (cnt < 0) {
            const usize run = static_cast<usize>(-static_cast<int>(cnt));
            if (p + run > src_len || dst.size() + run > expected) return false;
            dst.insert(dst.end(), src + p, src + p + run);
            p += run;
        } else {
            const usize rep = static_cast<usize>(cnt) + 1u;
            if (p >= src_len || dst.size() + rep > expected) return false;
            const u8 val = src[p++];
            dst.insert(dst.end(), rep, val);
        }
    }
    if (dst.size() != expected) return false;
    exr_unpredict_and_deinterleave(dst);
    return true;
}

bool exr_decompress_zip(const u8* src, usize src_len, std::vector<u8>& dst, usize expected) {
    if (expected == 0 || expected > 0x7FFFFFFFu || src_len > 0x7FFFFFFFu) return false;
    dst.resize(expected);
    const int dec = stbi_zlib_decode_buffer(reinterpret_cast<char*>(dst.data()), static_cast<int>(expected),
                                            reinterpret_cast<const char*>(src), static_cast<int>(src_len));
    if (dec <= 0) return false;
    dst.resize(static_cast<usize>(dec));
    exr_unpredict_and_deinterleave(dst);
    return dst.size() == expected;
}

// ---- EXR PIZ Decompression (Bitmap + Canonical Huffman + 2D Haar Wavelet + Reverse LUT) ----
constexpr int kHufEncBits = 16;
constexpr int kHufDecBits = 14;
constexpr usize kHufEncSize = (1u << kHufEncBits) + 1u;
constexpr usize kHufDecSize = 1u << kHufDecBits;
constexpr u32 kHufDecMask = static_cast<u32>(kHufDecSize - 1u);
constexpr int kShortZeroCodeRun = 59;
constexpr int kLongZeroCodeRun = 63;
constexpr int kShortestLongRun = 2 + kLongZeroCodeRun - kShortZeroCodeRun;

struct HufDecEntry {
    int len = 0;
    int lit = 0;
    std::vector<int> p;
};

struct BitReader {
    const u8* ptr = nullptr;
    const u8* end = nullptr;
    u64 c = 0;
    int lc = 0;

    void fill(int need) noexcept {
        while (lc < need && ptr < end) {
            c = (c << 8u) | static_cast<u64>(*ptr++);
            lc += 8;
        }
    }
    u64 get(int n) noexcept {
        fill(n);
        if (lc < n) {
            const int avail = lc;
            lc = 0;
            return avail > 0 ? (c << static_cast<u32>(n - avail)) & ((1ull << n) - 1ull) : 0ull;
        }
        lc -= n;
        return (c >> static_cast<u32>(lc)) & ((1ull << n) - 1ull);
    }
};

void huf_canonical_code_table(std::vector<u64>& hcode) {
    u64 n[59]{};
    for (u64 v : hcode) {
        if (v < 59u) ++n[v];
    }
    u64 c = 0;
    for (int i = 58; i > 0; --i) {
        const u64 nc = (c + n[i]) >> 1u;
        n[i] = c;
        c = nc;
    }
    for (u64& v : hcode) {
        const u64 l = v;
        if (l > 0 && l < 59u) {
            v = l | (n[l]++ << 6u);
        }
    }
}

bool huf_unpack_enc_table(const u8* src, usize src_len, u32 im, u32 iM, std::vector<u64>& hcode) {
    hcode.assign(kHufEncSize, 0ull);
    BitReader br{src, src + src_len, 0, 0};
    for (u32 idx = im; idx <= iM; ++idx) {
        if (br.ptr >= br.end && br.lc < 6) return false;
        const u64 l = br.get(6);
        hcode[idx] = l;
        if (l == static_cast<u64>(kLongZeroCodeRun)) {
            const u32 zr = static_cast<u32>(br.get(8)) + static_cast<u32>(kShortestLongRun);
            if (idx + zr > iM + 1u) return false;
            for (u32 k = 0; k < zr; ++k) hcode[idx + k] = 0ull;
            idx += zr - 1u;
        } else if (l >= static_cast<u64>(kShortZeroCodeRun)) {
            const u32 zr = static_cast<u32>(l) - static_cast<u32>(kShortZeroCodeRun) + 2u;
            if (idx + zr > iM + 1u) return false;
            for (u32 k = 0; k < zr; ++k) hcode[idx + k] = 0ull;
            idx += zr - 1u;
        }
    }
    huf_canonical_code_table(hcode);
    return true;
}

bool huf_build_dec_table(const std::vector<u64>& hcode, u32 im, u32 iM, std::vector<HufDecEntry>& hdec) {
    hdec.assign(kHufDecSize, HufDecEntry{});
    for (u32 i = im; i <= iM; ++i) {
        const u64 c = hcode[i] >> 6u;
        const int l = static_cast<int>(hcode[i] & 63u);
        if (l == 0) continue;
        if (c >= (1ull << l)) return false;
        if (l > kHufDecBits) {
            HufDecEntry& pl = hdec[static_cast<usize>(c >> static_cast<u32>(l - kHufDecBits))];
            if (pl.len != 0) return false;
            pl.p.push_back(static_cast<int>(i));
        } else {
            const usize start = static_cast<usize>(c << static_cast<u32>(kHufDecBits - l));
            const usize count = usize{1} << static_cast<u32>(kHufDecBits - l);
            for (usize k = 0; k < count; ++k) {
                HufDecEntry& pl = hdec[start + k];
                if (pl.len != 0 || !pl.p.empty()) return false;
                pl.len = l;
                pl.lit = static_cast<int>(i);
            }
        }
    }
    return true;
}

bool huf_decode(const std::vector<u64>& hcode, const std::vector<HufDecEntry>& hdec,
                const u8* in, int nbits, u32 rlc, u16* out, usize no) {
    u64 c = 0;
    int lc = 0;
    usize out_i = 0;
    const u8* p = in;
    const u8* in_end = in + ((nbits + 7) >> 3);

    auto get_char = [&]() noexcept {
        c = (c << 8u) | static_cast<u64>(*p++);
        lc += 8;
    };
    auto emit_sym = [&](u32 sym) -> bool {
        if (sym == rlc) {
            if (lc < 8) {
                if (p >= in_end) return false;
                get_char();
            }
            lc -= 8;
            const u32 cs = static_cast<u32>((c >> static_cast<u32>(lc)) & 0xFFu);
            if (out_i == 0 || out_i + cs > no) return false;
            const u16 s = out[out_i - 1];
            for (u32 k = 0; k < cs; ++k) out[out_i++] = s;
        } else {
            if (out_i >= no) return false;
            out[out_i++] = static_cast<u16>(sym);
        }
        return true;
    };

    const u8* fast_end = in + (nbits >> 3);
    while (p < fast_end) {
        get_char();
        while (lc >= kHufDecBits) {
            const HufDecEntry& pl = hdec[static_cast<usize>((c >> static_cast<u32>(lc - kHufDecBits)) & kHufDecMask)];
            if (pl.len > 0) {
                lc -= pl.len;
                if (!emit_sym(static_cast<u32>(pl.lit))) return false;
            } else {
                bool matched = false;
                for (int sym : pl.p) {
                    const int l = static_cast<int>(hcode[static_cast<usize>(sym)] & 63u);
                    while (lc < l && p < in_end) get_char();
                    if (lc >= l) {
                        const u64 code = (c >> static_cast<u32>(lc - l)) & ((1ull << l) - 1ull);
                        if (code == (hcode[static_cast<usize>(sym)] >> 6u)) {
                            lc -= l;
                            if (!emit_sym(static_cast<u32>(sym))) return false;
                            matched = true;
                            break;
                        }
                    }
                }
                if (!matched) return false;
            }
        }
    }

    const int rem_bits = (8 - (nbits & 7)) & 7;
    if (p < in_end) {
        get_char();
    }
    c >>= static_cast<u32>(rem_bits);
    lc -= rem_bits;

    while (lc > 0 && out_i < no) {
        const HufDecEntry& pl = hdec[static_cast<usize>((c << static_cast<u32>(kHufDecBits - lc)) & kHufDecMask)];
        if (pl.len > 0 && pl.len <= lc) {
            lc -= pl.len;
            if (!emit_sym(static_cast<u32>(pl.lit))) return false;
        } else {
            return false;
        }
    }
    return out_i == no;
}

bool huf_uncompress(const u8* compressed, usize n_compressed, u16* raw, usize n_raw) {
    if (n_compressed == 0) return n_raw == 0;
    if (n_compressed < 20) return false;
    const u32 im = read_u32_le(compressed + 0);
    const u32 iM = read_u32_le(compressed + 4);
    const u32 nbits = read_u32_le(compressed + 12);
    if (im >= kHufEncSize || iM >= kHufEncSize || im > iM) return false;
    const usize table_off = 20;
    const usize bits_bytes = (static_cast<usize>(nbits) + 7u) >> 3u;
    if (table_off + bits_bytes > n_compressed) return false;

    std::vector<u64> hcode;
    // tableLength is at offset 8; use full remaining prefix safely
    const u32 table_len = read_u32_le(compressed + 8);
    if (table_off + table_len > n_compressed) return false;
    if (!huf_unpack_enc_table(compressed + table_off, table_len, im, iM, hcode)) return false;

    std::vector<HufDecEntry> hdec;
    if (!huf_build_dec_table(hcode, im, iM, hdec)) return false;

    const usize data_off = table_off + table_len;
    if (data_off + bits_bytes > n_compressed) return false;
    return huf_decode(hcode, hdec, compressed + data_off, static_cast<int>(nbits), iM, raw, n_raw);
}

void wdec14(u16 l, u16 h, u16& a, u16& b) noexcept {
    const i16 ls = static_cast<i16>(l);
    const i16 hs = static_cast<i16>(h);
    const int hi = hs;
    const int ai = ls + (hi & 1) + (hi >> 1);
    const int bi = ai - hi;
    a = static_cast<u16>(ai);
    b = static_cast<u16>(bi);
}

void wdec16(u16 l, u16 h, u16& a, u16& b) noexcept {
    constexpr int kMod = 1 << 16;
    constexpr int kOff = 1 << 15;
    const int m = static_cast<int>(l);
    const int d = static_cast<int>(h);
    const int bb = (m - (d >> 1)) & (kMod - 1);
    const int aa = (d + bb - kOff) & (kMod - 1);
    a = static_cast<u16>(aa);
    b = static_cast<u16>(bb);
}

void wav2_decode(u16* in, usize nx, usize ox, usize ny, usize oy, u16 mx) noexcept {
    const bool w14 = (mx < (1u << 14u));
    const usize n = (nx > ny) ? ny : nx;
    usize p = 1;
    while (p <= n) p <<= 1u;
    p >>= 1u;

    while (p >= 1) {
        const usize p2 = p << 1u;
        u16* py = in;
        u16* ey = in + oy * (ny - p2);
        const usize oy1 = oy * p;
        const usize oy2 = oy * p2;
        const usize ox1 = ox * p;
        const usize ox2 = ox * p2;

        if (ny >= p2) {
            for (; py <= ey; py += oy2) {
                u16* px = py;
                u16* ex = py + ox * (nx - p2);
                if (nx >= p2) {
                    for (; px <= ex; px += ox2) {
                        u16* p01 = px + ox1;
                        u16* p10 = px + oy1;
                        u16* p11 = p10 + ox1;
                        u16 i00, i01, i10, i11;
                        if (w14) {
                            wdec14(*px, *p10, i00, i10);
                            wdec14(*p01, *p11, i01, i11);
                            wdec14(i00, i01, *px, *p01);
                            wdec14(i10, i11, *p10, *p11);
                        } else {
                            wdec16(*px, *p10, i00, i10);
                            wdec16(*p01, *p11, i01, i11);
                            wdec16(i00, i01, *px, *p01);
                            wdec16(i10, i11, *p10, *p11);
                        }
                    }
                }
                if (nx & p) {
                    u16* p10 = px + oy1;
                    u16 i00, i10;
                    if (w14) wdec14(*px, *p10, i00, i10);
                    else     wdec16(*px, *p10, i00, i10);
                    *px = i00;
                    *p10 = i10;
                }
            }
        }
        if (ny & p) {
            u16* px = py;
            u16* ex = py + ox * (nx - p2);
            if (nx >= p2) {
                for (; px <= ex; px += ox2) {
                    u16* p01 = px + ox1;
                    u16 i00, i01;
                    if (w14) wdec14(*px, *p01, i00, i01);
                    else     wdec16(*px, *p01, i00, i01);
                    *px = i00;
                    *p01 = i01;
                }
            }
        }
        p >>= 1u;
    }
}

bool exr_decompress_piz(const u8* src, usize src_len, const std::vector<ExrChannel>& channels,
                        u32 chunk_w, u32 chunk_h, std::vector<u8>& dst) {
    if (src_len < 8) return false;
    const u16 min_nz = read_u16_le(src + 0);
    const u16 max_nz = read_u16_le(src + 2);
    if (max_nz >= 8192u) return false;

    std::array<u8, 8192> bitmap{};
    usize pos = 4;
    if (min_nz <= max_nz) {
        const usize b_len = static_cast<usize>(max_nz - min_nz) + 1u;
        if (pos + b_len > src_len) return false;
        std::memcpy(bitmap.data() + min_nz, src + pos, b_len);
        pos += b_len;
    }

    // Build reverse LUT from bitmap (bit 0 is implicitly 1 per OpenEXR spec)
    std::vector<u16> lut(65536, 0u);
    u32 k = 0;
    for (u32 i = 0; i < 65536u; ++i) {
        if (i == 0u || ((bitmap[i >> 3u] & (1u << (i & 7u))) != 0u)) {
            lut[k++] = static_cast<u16>(i);
        }
    }
    const u16 max_val = static_cast<u16>(k > 0 ? k - 1u : 0u);

    if (pos + 4 > src_len) return false;
    const u32 huf_len = read_u32_le(src + pos);
    pos += 4;
    if (pos + huf_len > src_len) return false;

    usize total_u16 = 0;
    for (const auto& ch : channels) {
        const usize u16_per_px = ch.byte_size / 2u;
        const usize cw = (chunk_w + static_cast<u32>(ch.x_sampling) - 1u) / static_cast<u32>(ch.x_sampling);
        const usize ch_h = (chunk_h + static_cast<u32>(ch.y_sampling) - 1u) / static_cast<u32>(ch.y_sampling);
        total_u16 += cw * ch_h * u16_per_px;
    }

    std::vector<u16> tmp(total_u16, 0u);
    if (!huf_uncompress(src + pos, huf_len, tmp.data(), total_u16)) {
        return false;
    }

    // Inverse 2D Haar wavelet per channel & per 16-bit word plane
    usize ch_off = 0;
    for (const auto& ch : channels) {
        const usize u16_per_px = ch.byte_size / 2u;
        const usize cw = (chunk_w + static_cast<u32>(ch.x_sampling) - 1u) / static_cast<u32>(ch.x_sampling);
        const usize ch_h = (chunk_h + static_cast<u32>(ch.y_sampling) - 1u) / static_cast<u32>(ch.y_sampling);
        for (usize j = 0; j < u16_per_px; ++j) {
            wav2_decode(tmp.data() + ch_off + j, cw, u16_per_px, ch_h, cw * u16_per_px, max_val);
        }
        ch_off += cw * ch_h * u16_per_px;
    }

    // Apply reverse LUT
    for (u16& v : tmp) {
        v = lut[v];
    }

    // Repack from channel-planar (PIZ layout) into standard EXR scanline-interleaved layout:
    // for each y: for each channel: chunk_w * byte_size
    usize bytes_per_row = 0;
    for (const auto& ch : channels) bytes_per_row += static_cast<usize>(chunk_w) * ch.byte_size;
    dst.assign(bytes_per_row * chunk_h, 0u);

    std::vector<usize> ch_base(channels.size(), 0u);
    usize cur_base = 0;
    for (usize ci = 0; ci < channels.size(); ++ci) {
        ch_base[ci] = cur_base;
        const usize u16_per_px = channels[ci].byte_size / 2u;
        cur_base += static_cast<usize>(chunk_w) * chunk_h * u16_per_px;
    }

    u8* out_p = dst.data();
    for (u32 y = 0; y < chunk_h; ++y) {
        for (usize ci = 0; ci < channels.size(); ++ci) {
            const usize u16_per_px = channels[ci].byte_size / 2u;
            const usize row_u16 = static_cast<usize>(chunk_w) * u16_per_px;
            const u16* row_src = tmp.data() + ch_base[ci] + static_cast<usize>(y) * row_u16;
            std::memcpy(out_p, row_src, row_u16 * 2u);
            out_p += row_u16 * 2u;
        }
    }
    return true;
}

bool exr_decompress_pxr24(const u8* src, usize src_len, const std::vector<ExrChannel>& channels,
                          u32 chunk_w, u32 chunk_h, std::vector<u8>& dst) {
    usize packed_expected = 0;
    usize raw_expected = 0;
    for (const auto& ch : channels) {
        const usize p_sz = (ch.pixel_type == 2) ? 3u : ch.byte_size;
        packed_expected += static_cast<usize>(chunk_w) * chunk_h * p_sz;
        raw_expected += static_cast<usize>(chunk_w) * chunk_h * ch.byte_size;
    }
    if (packed_expected == 0 || packed_expected > 0x7FFFFFFFu || src_len > 0x7FFFFFFFu) return false;
    std::vector<u8> tmp(packed_expected);
    const int dec = stbi_zlib_decode_buffer(reinterpret_cast<char*>(tmp.data()), static_cast<int>(packed_expected),
                                            reinterpret_cast<const char*>(src), static_cast<int>(src_len));
    if (dec <= 0 || static_cast<usize>(dec) != packed_expected) return false;

    dst.assign(raw_expected, 0u);
    const u8* in_p = tmp.data();
    u8* out_p = dst.data();
    for (u32 y = 0; y < chunk_h; ++y) {
        for (const auto& ch : channels) {
            u32 pixel = 0;
            if (ch.pixel_type == 1) { // HALF (2 bytes)
                const u8* p0 = in_p;
                const u8* p1 = in_p + chunk_w;
                in_p += static_cast<usize>(chunk_w) * 2u;
                for (u32 x = 0; x < chunk_w; ++x) {
                    const u32 diff = (static_cast<u32>(p0[x]) << 8u) | static_cast<u32>(p1[x]);
                    pixel += diff;
                    out_p[0] = static_cast<u8>(pixel & 0xFFu);
                    out_p[1] = static_cast<u8>((pixel >> 8u) & 0xFFu);
                    out_p += 2;
                }
            } else if (ch.pixel_type == 2) { // FLOAT (24-bit stored -> 32-bit restored)
                const u8* p0 = in_p;
                const u8* p1 = in_p + chunk_w;
                const u8* p2 = in_p + static_cast<usize>(chunk_w) * 2u;
                in_p += static_cast<usize>(chunk_w) * 3u;
                for (u32 x = 0; x < chunk_w; ++x) {
                    const u32 diff = (static_cast<u32>(p0[x]) << 24u) |
                                     (static_cast<u32>(p1[x]) << 16u) |
                                     (static_cast<u32>(p2[x]) << 8u);
                    pixel += diff;
                    out_p[0] = static_cast<u8>(pixel & 0xFFu);
                    out_p[1] = static_cast<u8>((pixel >> 8u) & 0xFFu);
                    out_p[2] = static_cast<u8>((pixel >> 16u) & 0xFFu);
                    out_p[3] = static_cast<u8>((pixel >> 24u) & 0xFFu);
                    out_p += 4;
                }
            } else { // UINT (4 bytes)
                const u8* p0 = in_p;
                const u8* p1 = in_p + chunk_w;
                const u8* p2 = in_p + static_cast<usize>(chunk_w) * 2u;
                const u8* p3 = in_p + static_cast<usize>(chunk_w) * 3u;
                in_p += static_cast<usize>(chunk_w) * 4u;
                for (u32 x = 0; x < chunk_w; ++x) {
                    const u32 diff = (static_cast<u32>(p0[x]) << 24u) | (static_cast<u32>(p1[x]) << 16u) |
                                     (static_cast<u32>(p2[x]) << 8u) | static_cast<u32>(p3[x]);
                    pixel += diff;
                    out_p[0] = static_cast<u8>(pixel & 0xFFu);
                    out_p[1] = static_cast<u8>((pixel >> 8u) & 0xFFu);
                    out_p[2] = static_cast<u8>((pixel >> 16u) & 0xFFu);
                    out_p[3] = static_cast<u8>((pixel >> 24u) & 0xFFu);
                    out_p += 4;
                }
            }
        }
    }
    return true;
}

bool decode_exr(const std::vector<u8>& data, std::vector<f32>& out_rgba, u32& out_w, u32& out_h,
                std::string& out_fmt, std::string* err) {
    if (data.size() < 16 || read_u32_le(data.data()) != 0x01312F76u) {
        if (err) *err = "Invalid OpenEXR magic";
        return false;
    }
    const u32 ver_flags = read_u32_le(data.data() + 4);
    const bool is_tiled = (ver_flags & 0x200u) != 0u;
    const bool is_deep = (ver_flags & 0x800u) != 0u;
    const bool is_multipart = (ver_flags & 0x1000u) != 0u;
    if (is_deep) {
        if (err) *err = "OpenEXR deep scanline images are not supported";
        return false;
    }

    usize pos = 8;
    auto read_cstr = [&](std::string& s) -> bool {
        s.clear();
        while (pos < data.size()) {
            const char ch = static_cast<char>(data[pos++]);
            if (ch == '\0') return true;
            s.push_back(ch);
        }
        return false;
    };

    std::vector<ExrChannel> channels;
    u8 compression = 0;
    u8 line_order = 0;
    i32 dw_xmin = 0, dw_ymin = 0, dw_xmax = -1, dw_ymax = -1;
    u32 tile_x = 0, tile_y = 0;
    bool has_tiles_attr = false;

    auto parse_header_part = [&]() -> bool {
        std::string attr_name, attr_type;
        while (pos < data.size()) {
            if (data[pos] == 0u) {
                ++pos;
                return true;
            }
            if (!read_cstr(attr_name) || !read_cstr(attr_type)) return false;
            if (pos + 4 > data.size()) return false;
            const u32 attr_sz = read_u32_le(data.data() + pos);
            pos += 4;
            if (pos + attr_sz > data.size()) return false;
            const usize attr_end = pos + attr_sz;

            if (attr_name == "channels" && channels.empty()) {
                usize cp = pos;
                while (cp < attr_end && data[cp] != 0u) {
                    ExrChannel ch;
                    while (cp < attr_end && data[cp] != 0u) ch.name.push_back(static_cast<char>(data[cp++]));
                    if (cp >= attr_end) break;
                    ++cp; // skip NUL
                    if (cp + 16 > attr_end) break;
                    ch.pixel_type = read_i32_le(data.data() + cp);
                    ch.x_sampling = std::max(1, read_i32_le(data.data() + cp + 8));
                    ch.y_sampling = std::max(1, read_i32_le(data.data() + cp + 12));
                    ch.byte_size = (ch.pixel_type == 1) ? 2u : 4u;
                    cp += 16;

                    // Match R/G/B/A/Y (including layer-prefixed names like "RGBA.R" or "Beauty.G")
                    std::string tail = ch.name;
                    if (const usize dot = tail.rfind('.'); dot != std::string::npos) {
                        tail = tail.substr(dot + 1);
                    }
                    if (tail == "R" || tail == "r")      ch.target_rgba = 0;
                    else if (tail == "G" || tail == "g") ch.target_rgba = 1;
                    else if (tail == "B" || tail == "b") ch.target_rgba = 2;
                    else if (tail == "A" || tail == "a") ch.target_rgba = 3;
                    else if (tail == "Y" || tail == "y") ch.target_rgba = 4;
                    channels.push_back(std::move(ch));
                }
            } else if (attr_name == "compression" && attr_sz >= 1) {
                compression = data[pos];
            } else if (attr_name == "lineOrder" && attr_sz >= 1) {
                line_order = data[pos];
            } else if (attr_name == "dataWindow" && attr_sz >= 16) {
                dw_xmin = read_i32_le(data.data() + pos + 0);
                dw_ymin = read_i32_le(data.data() + pos + 4);
                dw_xmax = read_i32_le(data.data() + pos + 8);
                dw_ymax = read_i32_le(data.data() + pos + 12);
            } else if (attr_name == "tiles" && attr_sz >= 9) {
                tile_x = read_u32_le(data.data() + pos + 0);
                tile_y = read_u32_le(data.data() + pos + 4);
                has_tiles_attr = true;
            }
            pos = attr_end;
        }
        return false;
    };

    if (!parse_header_part()) {
        if (err) *err = "Truncated OpenEXR header";
        return false;
    }
    if (is_multipart) {
        // Skip remaining header parts until the empty part terminator (0x00)
        while (pos < data.size() && data[pos] != 0u) {
            std::string dummy_n, dummy_t;
            while (pos < data.size() && data[pos] != 0u) {
                if (!read_cstr(dummy_n) || !read_cstr(dummy_t) || pos + 4 > data.size()) return false;
                const u32 sz = read_u32_le(data.data() + pos);
                pos += 4 + sz;
            }
            if (pos < data.size()) ++pos;
        }
        if (pos < data.size() && data[pos] == 0u) ++pos;
    }

    if (dw_xmax < dw_xmin || dw_ymax < dw_ymin || channels.empty()) {
        if (err) *err = "Invalid OpenEXR dataWindow or channels";
        return false;
    }
    const u32 width = static_cast<u32>(dw_xmax - dw_xmin + 1);
    const u32 height = static_cast<u32>(dw_ymax - dw_ymin + 1);
    const u64 pixel_count = static_cast<u64>(width) * static_cast<u64>(height);
    if (width == 0 || height == 0 || width > 16384u || height > 16384u ||
        pixel_count > 64ull * 1024ull * 1024ull) {
        if (err) *err = "OpenEXR dimensions exceed safe memory budget (max 64M pixels)";
        return false;
    }
    if (compression > 5u) {
        if (err) *err = "Unsupported OpenEXR compression (" + std::to_string(compression) +
                        "; supported: NONE, RLE, ZIPS, ZIP, PIZ, PXR24)";
        return false;
    }
    static constexpr const char* kCompNames[6] = {"NONE", "RLE", "ZIPS", "ZIP", "PIZ", "PXR24"};
    out_fmt = std::string("OpenEXR (") + kCompNames[compression] + (is_tiled ? ", Tiled)" : ")");

    u32 lines_per_block = 1;
    if (compression == 3u || compression == 5u) lines_per_block = 16;
    else if (compression == 4u) lines_per_block = 32;

    usize num_chunks = 0;
    if (is_tiled && has_tiles_attr && tile_x > 0 && tile_y > 0) {
        const usize nx_t = (width + tile_x - 1u) / tile_x;
        const usize ny_t = (height + tile_y - 1u) / tile_y;
        num_chunks = nx_t * ny_t;
    } else {
        num_chunks = (height + lines_per_block - 1u) / lines_per_block;
    }
    if (pos + num_chunks * 8u > data.size()) {
        if (err) *err = "Truncated OpenEXR offset table";
        return false;
    }
    std::vector<u64> offsets(num_chunks);
    for (usize i = 0; i < num_chunks; ++i) {
        offsets[i] = read_u64_le(data.data() + pos + i * 8u);
    }

    out_w = width;
    out_h = height;
    out_rgba.assign(static_cast<usize>(width) * height * 4u, 0.0f);
    for (usize i = 3; i < out_rgba.size(); i += 4u) out_rgba[i] = 1.0f;

    std::vector<u8> block_raw;
    auto unpack_block = [&](const u8* src, usize src_len, u32 bw, u32 bh) -> bool {
        usize expected = 0;
        for (const auto& ch : channels) expected += static_cast<usize>(bw) * bh * ch.byte_size;
        if (compression == 0u || src_len == expected) {
            if (src_len < expected) return false;
            block_raw.assign(src, src + expected);
            return true;
        }
        if (compression == 1u) return exr_decompress_rle(src, src_len, block_raw, expected);
        if (compression == 2u || compression == 3u) return exr_decompress_zip(src, src_len, block_raw, expected);
        if (compression == 4u) return exr_decompress_piz(src, src_len, channels, bw, bh, block_raw);
        if (compression == 5u) return exr_decompress_pxr24(src, src_len, channels, bw, bh, block_raw);
        return false;
    };

    auto scatter_block = [&](u32 dst_x0, u32 dst_y0, u32 bw, u32 bh) {
        const u8* p = block_raw.data();
        const u8* p_end = block_raw.data() + block_raw.size();
        for (u32 ly = 0; ly < bh; ++ly) {
            const u32 gy = dst_y0 + ly;
            if (gy >= height) break;
            for (const auto& ch : channels) {
                const usize row_bytes = static_cast<usize>(bw) * ch.byte_size;
                if (p + row_bytes > p_end) return;
                if (ch.target_rgba >= 0) {
                    const usize dst_row = static_cast<usize>(gy) * width * 4u;
                    for (u32 lx = 0; lx < bw; ++lx) {
                        const u32 gx = dst_x0 + lx;
                        if (gx >= width) continue;
                        f32 v = 0.0f;
                        const u8* sp = p + static_cast<usize>(lx) * ch.byte_size;
                        if (ch.pixel_type == 1)      v = half_to_float(read_u16_le(sp));
                        else if (ch.pixel_type == 2) v = read_f32_le(sp);
                        else                         v = static_cast<f32>(read_u32_le(sp));
                        if (!std::isfinite(v)) v = 0.0f;
                        const usize oidx = dst_row + static_cast<usize>(gx) * 4u;
                        if (ch.target_rgba == 4) {
                            out_rgba[oidx + 0] = v;
                            out_rgba[oidx + 1] = v;
                            out_rgba[oidx + 2] = v;
                        } else {
                            out_rgba[oidx + static_cast<usize>(ch.target_rgba)] = v;
                        }
                    }
                }
                p += row_bytes;
            }
        }
    };

    (void)line_order;
    for (u64 off : offsets) {
        if (off >= data.size()) continue;
        usize cp = static_cast<usize>(off);
        if (is_multipart) {
            if (cp + 4 > data.size()) continue;
            const u32 part_num = read_u32_le(data.data() + cp);
            cp += 4;
            if (part_num != 0u) continue;
        }
        if (is_tiled && has_tiles_attr && tile_x > 0 && tile_y > 0) {
            if (cp + 20 > data.size()) continue;
            const i32 tx = read_i32_le(data.data() + cp + 0);
            const i32 ty = read_i32_le(data.data() + cp + 4);
            const i32 lx = read_i32_le(data.data() + cp + 8);
            const i32 ly = read_i32_le(data.data() + cp + 12);
            const u32 packed_sz = read_u32_le(data.data() + cp + 16);
            cp += 20;
            if (lx != 0 || ly != 0 || tx < 0 || ty < 0) continue;
            if (cp + packed_sz > data.size()) continue;
            const u32 x0 = static_cast<u32>(tx) * tile_x;
            const u32 y0 = static_cast<u32>(ty) * tile_y;
            if (x0 >= width || y0 >= height) continue;
            const u32 bw = std::min(tile_x, width - x0);
            const u32 bh = std::min(tile_y, height - y0);
            if (!unpack_block(data.data() + cp, packed_sz, bw, bh)) {
                if (err) *err = "Failed to decompress OpenEXR tile";
                return false;
            }
            scatter_block(x0, y0, bw, bh);
        } else {
            if (cp + 8 > data.size()) continue;
            const i32 y_coord = read_i32_le(data.data() + cp + 0);
            const u32 packed_sz = read_u32_le(data.data() + cp + 4);
            cp += 8;
            if (cp + packed_sz > data.size()) continue;
            if (y_coord < dw_ymin || y_coord > dw_ymax) continue;
            const u32 y0 = static_cast<u32>(y_coord - dw_ymin);
            const u32 bh = std::min(lines_per_block, height - y0);
            if (!unpack_block(data.data() + cp, packed_sz, width, bh)) {
                if (err) *err = "Failed to decompress OpenEXR scanline block";
                return false;
            }
            scatter_block(0, y0, width, bh);
        }
    }
    return true;
}

// =========================================================================
// 2. Portable FloatMap (.pfm) Decoder (PF RGB / Pf Grayscale, LE & BE)
// =========================================================================
bool decode_pfm(const std::vector<u8>& data, std::vector<f32>& out_rgba, u32& out_w, u32& out_h,
                std::string& out_fmt, std::string* err) {
    if (data.size() < 12 || data[0] != 'P' || (data[1] != 'F' && data[1] != 'f')) {
        if (err) *err = "Invalid PFM header";
        return false;
    }
    const bool rgb = (data[1] == 'F');
    usize pos = 2;
    auto next_tok = [&](std::string& tok) -> bool {
        tok.clear();
        while (pos < data.size()) {
            const char c = static_cast<char>(data[pos]);
            if (c == '#') {
                while (pos < data.size() && data[pos] != '\n') ++pos;
            } else if (std::isspace(static_cast<unsigned char>(c))) {
                ++pos;
            } else {
                break;
            }
        }
        while (pos < data.size() && !std::isspace(static_cast<unsigned char>(data[pos]))) {
            tok.push_back(static_cast<char>(data[pos++]));
        }
        if (pos < data.size() && std::isspace(static_cast<unsigned char>(data[pos]))) ++pos;
        return !tok.empty();
    };
    std::string sw, sh, ss;
    if (!next_tok(sw) || !next_tok(sh) || !next_tok(ss)) return false;
    const i32 w = std::atoi(sw.c_str());
    const i32 h = std::atoi(sh.c_str());
    const f32 scale = static_cast<f32>(std::atof(ss.c_str()));
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768 || scale == 0.0f) return false;
    const bool big_endian = (scale > 0.0f);
    const f32 abs_scale = std::abs(scale);
    const usize comps = rgb ? 3u : 1u;
    const usize need = static_cast<usize>(w) * h * comps * 4u;
    if (pos + need > data.size()) return false;

    out_w = static_cast<u32>(w);
    out_h = static_cast<u32>(h);
    out_fmt = rgb ? "PFM RGB32F" : "PFM Gray32F";
    out_rgba.resize(static_cast<usize>(w) * h * 4u);
    const u8* p = data.data() + pos;
    // PFM stores rows bottom-to-top; flip vertically to standard top-to-bottom equirectangular!
    for (u32 y = 0; y < out_h; ++y) {
        const u32 src_y = out_h - 1u - y;
        const u8* row = p + static_cast<usize>(src_y) * out_w * comps * 4u;
        for (u32 x = 0; x < out_w; ++x) {
            const usize di = (static_cast<usize>(y) * out_w + x) * 4u;
            auto rf = [&](const u8* bp) { return (big_endian ? read_f32_be(bp) : read_f32_le(bp)) * abs_scale; };
            if (rgb) {
                const u8* sp = row + static_cast<usize>(x) * 12u;
                out_rgba[di + 0] = rf(sp + 0);
                out_rgba[di + 1] = rf(sp + 4);
                out_rgba[di + 2] = rf(sp + 8);
                out_rgba[di + 3] = 1.0f;
            } else {
                const f32 v = rf(row + static_cast<usize>(x) * 4u);
                out_rgba[di + 0] = v;
                out_rgba[di + 1] = v;
                out_rgba[di + 2] = v;
                out_rgba[di + 3] = 1.0f;
            }
        }
    }
    return true;
}

// =========================================================================
// 3. DirectX Float HDR DDS (.dds) Decoder (RGBA16F, RGBA32F, R11G11B10F, RGB9E5)
// =========================================================================
f32 unpack_uf11(u32 v) noexcept {
    const u32 exp = (v >> 6u) & 0x1Fu;
    const u32 mant = v & 0x3Fu;
    if (exp == 0u) return static_cast<f32>(mant) * (1.0f / (64.0f * 16384.0f));
    if (exp == 31u) return 65000.0f;
    return std::ldexp(1.0f + static_cast<f32>(mant) / 64.0f, static_cast<int>(exp) - 15);
}

f32 unpack_uf10(u32 v) noexcept {
    const u32 exp = (v >> 5u) & 0x1Fu;
    const u32 mant = v & 0x1Fu;
    if (exp == 0u) return static_cast<f32>(mant) * (1.0f / (32.0f * 16384.0f));
    if (exp == 31u) return 65000.0f;
    return std::ldexp(1.0f + static_cast<f32>(mant) / 32.0f, static_cast<int>(exp) - 15);
}

bool decode_dds_hdr(const std::vector<u8>& data, std::vector<f32>& out_rgba, u32& out_w, u32& out_h,
                    std::string& out_fmt, std::string* err) {
    if (data.size() < 128 || std::memcmp(data.data(), "DDS ", 4) != 0) {
        if (err) *err = "Invalid DDS header";
        return false;
    }
    const u32 height = read_u32_le(data.data() + 12);
    const u32 width = read_u32_le(data.data() + 16);
    const u32 pf_fourcc = read_u32_le(data.data() + 84);
    if (width == 0 || height == 0 || width > 32768u || height > 32768u) return false;

    u32 dxgi_fmt = 0;
    usize data_off = 128;
    if (pf_fourcc == 0x30315844u) { // "DX10"
        if (data.size() < 148) return false;
        dxgi_fmt = read_u32_le(data.data() + 128);
        data_off = 148;
    } else if (pf_fourcc == 113u) { // D3DFMT_A16B16G16R16F
        dxgi_fmt = 10u;
    } else if (pf_fourcc == 116u) { // D3DFMT_A32B32G32R32F
        dxgi_fmt = 2u;
    } else {
        if (err) *err = "Unsupported DDS pixel format (expected Float HDR: RGBA16F / RGBA32F / R11G11B10F / RGB9E5)";
        return false;
    }

    const usize npix = static_cast<usize>(width) * height;
    out_w = width;
    out_h = height;
    out_rgba.resize(npix * 4u);
    const u8* p = data.data() + data_off;

    if (dxgi_fmt == 10u) { // DXGI_FORMAT_R16G16B16A16_FLOAT
        if (data_off + npix * 8u > data.size()) return false;
        out_fmt = "DDS RGBA16F";
        for (usize i = 0; i < npix; ++i) {
            const u8* sp = p + i * 8u;
            out_rgba[i * 4 + 0] = half_to_float(read_u16_le(sp + 0));
            out_rgba[i * 4 + 1] = half_to_float(read_u16_le(sp + 2));
            out_rgba[i * 4 + 2] = half_to_float(read_u16_le(sp + 4));
            out_rgba[i * 4 + 3] = half_to_float(read_u16_le(sp + 6));
        }
        return true;
    }
    if (dxgi_fmt == 2u) { // DXGI_FORMAT_R32G32B32A32_FLOAT
        if (data_off + npix * 16u > data.size()) return false;
        out_fmt = "DDS RGBA32F";
        std::memcpy(out_rgba.data(), p, npix * 16u);
        return true;
    }
    if (dxgi_fmt == 6u) { // DXGI_FORMAT_R32G32B32_FLOAT
        if (data_off + npix * 12u > data.size()) return false;
        out_fmt = "DDS RGB32F";
        for (usize i = 0; i < npix; ++i) {
            const u8* sp = p + i * 12u;
            out_rgba[i * 4 + 0] = read_f32_le(sp + 0);
            out_rgba[i * 4 + 1] = read_f32_le(sp + 4);
            out_rgba[i * 4 + 2] = read_f32_le(sp + 8);
            out_rgba[i * 4 + 3] = 1.0f;
        }
        return true;
    }
    if (dxgi_fmt == 26u) { // DXGI_FORMAT_R11G11B10_FLOAT
        if (data_off + npix * 4u > data.size()) return false;
        out_fmt = "DDS R11G11B10F";
        for (usize i = 0; i < npix; ++i) {
            const u32 w32 = read_u32_le(p + i * 4u);
            out_rgba[i * 4 + 0] = unpack_uf11(w32 & 0x7FFu);
            out_rgba[i * 4 + 1] = unpack_uf11((w32 >> 11u) & 0x7FFu);
            out_rgba[i * 4 + 2] = unpack_uf10((w32 >> 22u) & 0x3FFu);
            out_rgba[i * 4 + 3] = 1.0f;
        }
        return true;
    }
    if (dxgi_fmt == 67u) { // DXGI_FORMAT_R9G9B9E5_SHAREDEXP
        if (data_off + npix * 4u > data.size()) return false;
        out_fmt = "DDS RGB9E5";
        for (usize i = 0; i < npix; ++i) {
            const u32 w32 = read_u32_le(p + i * 4u);
            const int exp = static_cast<int>((w32 >> 27u) & 0x1Fu) - 15 - 9;
            const f32 sc = std::ldexp(1.0f, exp);
            out_rgba[i * 4 + 0] = static_cast<f32>(w32 & 0x1FFu) * sc;
            out_rgba[i * 4 + 1] = static_cast<f32>((w32 >> 9u) & 0x1FFu) * sc;
            out_rgba[i * 4 + 2] = static_cast<f32>((w32 >> 18u) & 0x1FFu) * sc;
            out_rgba[i * 4 + 3] = 1.0f;
        }
        return true;
    }
    if (err) *err = "Unsupported DXGI HDR format (" + std::to_string(dxgi_fmt) + ")";
    return false;
}

// =========================================================================
// 4. Native 64-Bit Streaming Radiance HDR (.hdr / .hdri / .rgbe / .pic) Decoder
//    Handles ANY resolution (4K, 8K, 16K=16384x8192, 24K, 32K+) with ZERO INT_MAX
//    overflow and ~16x lower RAM via on-the-fly box downsampling!
//    Supports: #?RADIANCE / #?RGBE, 32-bit_rle_rgbe & 32-bit_rle_xyze, EXPOSURE=,
//    new-style adaptive RLE, old-style RLE, uncompressed RGBE, all orientations & CRLF!
// =========================================================================
class BufferedFileReader {
public:
    explicit BufferedFileReader(const std::filesystem::path& path)
        : file_(path, std::ios::binary), buf_(1u << 20) {}

    [[nodiscard]] bool ok() const noexcept { return file_.is_open(); }

    bool get_byte(u8& out) {
        if (pos_ >= end_ && !refill()) return false;
        out = buf_[pos_++];
        return true;
    }

    bool read_exact(u8* dst, usize count) {
        while (count > 0) {
            if (pos_ >= end_ && !refill()) return false;
            const usize take = std::min(count, end_ - pos_);
            std::memcpy(dst, buf_.data() + pos_, take);
            pos_ += take;
            dst += take;
            count -= take;
        }
        return true;
    }

    bool read_line(std::string& line, usize max_len = 4096) {
        line.clear();
        u8 b = 0;
        while (line.size() < max_len) {
            if (!get_byte(b)) return !line.empty();
            if (b == '\n') break;
            if (b != '\r') line.push_back(static_cast<char>(b));
        }
        return true;
    }

private:
    bool refill() {
        file_.read(reinterpret_cast<char*>(buf_.data()), static_cast<std::streamsize>(buf_.size()));
        const auto got = file_.gcount();
        pos_ = 0;
        end_ = got > 0 ? static_cast<usize>(got) : 0u;
        return end_ > 0;
    }

    std::ifstream file_;
    std::vector<u8> buf_;
    usize pos_ = 0;
    usize end_ = 0;
};

bool is_radiance_magic(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char hdr[16]{};
    f.read(hdr, sizeof(hdr));
    const auto got = f.gcount();
    if (got < 2) return false;
    return hdr[0] == '#' && hdr[1] == '?';
}

bool decode_radiance_hdr_streaming(const std::filesystem::path& path, u32 max_width,
                                   std::vector<f32>& out_rgba, u32& out_w, u32& out_h,
                                   std::string& out_fmt, std::string* err) {
    BufferedFileReader rd(path);
    if (!rd.ok()) {
        if (err) *err = "Cannot open Radiance HDR file";
        return false;
    }

    std::string line;
    if (!rd.read_line(line) || line.size() < 2 || line[0] != '#' || line[1] != '?') {
        if (err) *err = "Not a Radiance HDR header";
        return false;
    }

    bool is_xyze = false;
    bool format_seen = false;
    f64 exposure = 1.0;
    for (int guard = 0; guard < 2048; ++guard) {
        if (!rd.read_line(line)) {
            if (err) *err = "Unexpected EOF in Radiance HDR header";
            return false;
        }
        if (line.empty()) break; // blank line separates header from resolution line
        if (line[0] == '#') continue;
        // Trim leading whitespace
        const usize ns = line.find_first_not_of(" \t");
        if (ns == std::string::npos) break;
        const std::string_view sv(line.data() + ns, line.size() - ns);
        if (sv.rfind("FORMAT=", 0) == 0) {
            format_seen = true;
            std::string fv(sv.substr(7));
            for (char& c : fv) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (fv.find("xyze") != std::string::npos) {
                is_xyze = true;
            } else if (fv.find("rgbe") == std::string::npos) {
                if (err) *err = "Unsupported Radiance FORMAT=" + fv;
                return false;
            }
        } else if (sv.rfind("EXPOSURE=", 0) == 0) {
            const f64 ev = std::strtod(std::string(sv.substr(9)).c_str(), nullptr);
            if (std::isfinite(ev) && ev > 1e-6 && ev < 1e6) {
                exposure *= ev;
            }
        }
    }
    (void)format_seen;

    // Read resolution string (skip any extra blank lines some exporters emit)
    std::string res_line;
    for (int guard = 0; guard < 8; ++guard) {
        if (!rd.read_line(res_line)) {
            if (err) *err = "Missing Radiance HDR resolution line";
            return false;
        }
        if (!res_line.empty()) break;
    }

    // Parse orientation + dimensions: e.g. "-Y 8192 +X 16384", "+Y 2048 -X 4096", etc.
    char sign0 = 0, axis0 = 0, sign1 = 0, axis1 = 0;
    u32 dim0 = 0, dim1 = 0;
    {
        const char* p = res_line.c_str();
        auto skip_ws = [&]() {
            while (*p == ' ' || *p == '\t') ++p;
        };
        auto parse_axis = [&](char& sgn, char& ax, u32& val) -> bool {
            skip_ws();
            if (*p != '+' && *p != '-') return false;
            sgn = *p++;
            if (*p != 'X' && *p != 'Y' && *p != 'x' && *p != 'y') return false;
            ax = static_cast<char>(std::toupper(static_cast<unsigned char>(*p++)));
            skip_ws();
            char* endp = nullptr;
            const unsigned long v = std::strtoul(p, &endp, 10);
            if (endp == p || v == 0 || v > 65536ul) return false;
            val = static_cast<u32>(v);
            p = endp;
            return true;
        };
        if (!parse_axis(sign0, axis0, dim0) || !parse_axis(sign1, axis1, dim1) || axis0 == axis1) {
            if (err) *err = "Invalid Radiance HDR resolution: " + res_line;
            return false;
        }
    }

    const bool major_y = (axis0 == 'Y');
    const u32 src_h = major_y ? dim0 : dim1;
    const u32 src_w = major_y ? dim1 : dim0;
    const bool flip_y = major_y ? (sign0 == '+') : (sign1 == '+');
    const bool flip_x = major_y ? (sign1 == '-') : (sign0 == '-');

    // Compute exact GPU target dimensions <= max_width (e.g. 16384x8192 -> 4096x2048!)
    u32 dst_w = src_w;
    u32 dst_h = src_h;
    while (max_width > 0u && dst_w > max_width && dst_w > 2u && dst_h > 2u) {
        dst_w = std::max(1u, dst_w / 2u);
        dst_h = std::max(1u, dst_h / 2u);
    }

    out_w = dst_w;
    out_h = dst_h;
    out_rgba.assign(static_cast<usize>(dst_w) * dst_h * 4u, 0.0f);
    std::vector<u32> counts(static_cast<usize>(dst_w) * dst_h, 0u);

    // Precomputed 256-entry RGBE exponent LUT (eliminates millions of ldexp calls!)
    const f32 inv_exp = static_cast<f32>(1.0 / std::max(exposure, 1e-6));
    std::array<f32, 256> exp_lut{};
    exp_lut[0] = 0.0f;
    for (int e = 1; e < 256; ++e) {
        exp_lut[static_cast<usize>(e)] = std::ldexp(1.0f, e - 136) * inv_exp;
    }

    const u32 scan_len = major_y ? src_w : src_h;
    const u32 num_scans = major_y ? src_h : src_w;
    std::vector<u8> ch_r(scan_len), ch_g(scan_len), ch_b(scan_len), ch_e(scan_len);
    std::array<u8*, 4> ch_ptrs = {ch_r.data(), ch_g.data(), ch_b.data(), ch_e.data()};

    // Precompute X destination lookup table (zero division inside the 134-million-pixel inner loop!)
    std::vector<u32> map_x(src_w);
    for (u32 x = 0; x < src_w; ++x) {
        const u32 sx = flip_x ? (src_w - 1u - x) : x;
        map_x[x] = static_cast<u32>((static_cast<u64>(sx) * dst_w) / src_w);
    }

    for (u32 s = 0; s < num_scans; ++s) {
        u8 hdr4[4]{};
        if (!rd.read_exact(hdr4, 4)) {
            if (err) *err = "Truncated Radiance HDR scanline";
            return false;
        }
        const bool is_new_rle = (scan_len >= 8u && scan_len <= 32767u &&
                                 hdr4[0] == 2u && hdr4[1] == 2u && (hdr4[2] & 0x80u) == 0u &&
                                 ((static_cast<u32>(hdr4[2]) << 8u) | static_cast<u32>(hdr4[3])) == scan_len);
        if (is_new_rle) {
            for (u32 c = 0; c < 4u; ++c) {
                u8* dst = ch_ptrs[c];
                u32 x = 0;
                while (x < scan_len) {
                    u8 code = 0;
                    if (!rd.get_byte(code)) {
                        if (err) *err = "Truncated Radiance RLE stream";
                        return false;
                    }
                    if (code > 128u) {
                        const u32 run = static_cast<u32>(code - 128u);
                        u8 val = 0;
                        if (!rd.get_byte(val)) {
                            if (err) *err = "Truncated Radiance RLE run";
                            return false;
                        }
                        if (x + run > scan_len) {
                            if (err) *err = "Corrupt Radiance RLE run overflow";
                            return false;
                        }
                        std::memset(dst + x, val, run);
                        x += run;
                    } else {
                        const u32 lit = static_cast<u32>(code);
                        if (lit == 0u || x + lit > scan_len) {
                            if (err) *err = "Corrupt Radiance RLE literal";
                            return false;
                        }
                        if (!rd.read_exact(dst + x, lit)) {
                            if (err) *err = "Truncated Radiance RLE literal";
                            return false;
                        }
                        x += lit;
                    }
                }
            }
        } else {
            // Raw uncompressed RGBE or old-style flat RLE (first pixel already in hdr4!)
            ch_r[0] = hdr4[0];
            ch_g[0] = hdr4[1];
            ch_b[0] = hdr4[2];
            ch_e[0] = hdr4[3];
            u32 x = 1;
            u32 rshift = 0;
            while (x < scan_len) {
                u8 px[4]{};
                if (!rd.read_exact(px, 4)) {
                    if (err) *err = "Truncated raw Radiance scanline";
                    return false;
                }
                if (px[0] == 1u && px[1] == 1u && px[2] == 1u) {
                    const u32 run = static_cast<u32>(px[3]) << rshift;
                    rshift += 8u;
                    const u8 pr = ch_r[x - 1], pg = ch_g[x - 1], pb = ch_b[x - 1], pe = ch_e[x - 1];
                    const u32 end_x = std::min(scan_len, x + run);
                    for (; x < end_x; ++x) {
                        ch_r[x] = pr;
                        ch_g[x] = pg;
                        ch_b[x] = pb;
                        ch_e[x] = pe;
                    }
                } else {
                    ch_r[x] = px[0];
                    ch_g[x] = px[1];
                    ch_b[x] = px[2];
                    ch_e[x] = px[3];
                    ++x;
                    rshift = 0;
                }
            }
        }

        if (major_y) {
            const u32 sy = flip_y ? (src_h - 1u - s) : s;
            const u32 ty = static_cast<u32>((static_cast<u64>(sy) * dst_h) / src_h);
            const usize row_base = static_cast<usize>(ty) * dst_w;
            f32* out_row = out_rgba.data() + row_base * 4u;
            u32* cnt_row = counts.data() + row_base;
            if (!is_xyze) {
                for (u32 x = 0; x < src_w; ++x) {
                    const u32 tx = map_x[x];
                    const u8 e = ch_e[x];
                    if (e != 0u) {
                        const f32 sc = exp_lut[e];
                        f32* dp = out_row + static_cast<usize>(tx) * 4u;
                        dp[0] += (static_cast<f32>(ch_r[x]) + 0.5f) * sc;
                        dp[1] += (static_cast<f32>(ch_g[x]) + 0.5f) * sc;
                        dp[2] += (static_cast<f32>(ch_b[x]) + 0.5f) * sc;
                    }
                    ++cnt_row[tx];
                }
            } else {
                for (u32 x = 0; x < src_w; ++x) {
                    const u32 tx = map_x[x];
                    const u8 e = ch_e[x];
                    if (e != 0u) {
                        const f32 sc = exp_lut[e];
                        const f32 X = (static_cast<f32>(ch_r[x]) + 0.5f) * sc;
                        const f32 Y = (static_cast<f32>(ch_g[x]) + 0.5f) * sc;
                        const f32 Z = (static_cast<f32>(ch_b[x]) + 0.5f) * sc;
                        f32* dp = out_row + static_cast<usize>(tx) * 4u;
                        dp[0] += std::max(0.0f,  3.2404542f * X - 1.5371385f * Y - 0.4985314f * Z);
                        dp[1] += std::max(0.0f, -0.9692660f * X + 1.8760108f * Y + 0.0415560f * Z);
                        dp[2] += std::max(0.0f,  0.0556434f * X - 0.2040259f * Y + 1.0572252f * Z);
                    }
                    ++cnt_row[tx];
                }
            }
        } else {
            // Transposed X-major Radiance layout
            const u32 sx = flip_x ? (src_w - 1u - s) : s;
            const u32 tx = static_cast<u32>((static_cast<u64>(sx) * dst_w) / src_w);
            for (u32 y = 0; y < src_h; ++y) {
                const u32 sy = flip_y ? (src_h - 1u - y) : y;
                const u32 ty = static_cast<u32>((static_cast<u64>(sy) * dst_h) / src_h);
                const usize pidx = static_cast<usize>(ty) * dst_w + tx;
                const u8 e = ch_e[y];
                if (e != 0u) {
                    const f32 sc = exp_lut[e];
                    f32 r = (static_cast<f32>(ch_r[y]) + 0.5f) * sc;
                    f32 g = (static_cast<f32>(ch_g[y]) + 0.5f) * sc;
                    f32 b = (static_cast<f32>(ch_b[y]) + 0.5f) * sc;
                    if (is_xyze) {
                        const f32 X = r, Y = g, Z = b;
                        r = std::max(0.0f,  3.2404542f * X - 1.5371385f * Y - 0.4985314f * Z);
                        g = std::max(0.0f, -0.9692660f * X + 1.8760108f * Y + 0.0415560f * Z);
                        b = std::max(0.0f,  0.0556434f * X - 0.2040259f * Y + 1.0572252f * Z);
                    }
                    out_rgba[pidx * 4u + 0] += r;
                    out_rgba[pidx * 4u + 1] += g;
                    out_rgba[pidx * 4u + 2] += b;
                }
                ++counts[pidx];
            }
        }
    }

    const usize npix = static_cast<usize>(dst_w) * dst_h;
    for (usize i = 0; i < npix; ++i) {
        const f32 inv_c = counts[i] > 1u ? (1.0f / static_cast<f32>(counts[i])) : 1.0f;
        out_rgba[i * 4u + 0] *= inv_c;
        out_rgba[i * 4u + 1] *= inv_c;
        out_rgba[i * 4u + 2] *= inv_c;
        out_rgba[i * 4u + 3] = 1.0f;
    }

    if (src_w != dst_w) {
        out_fmt = std::string(is_xyze ? "Radiance XYZE " : "Radiance HDR ") +
                  std::to_string(src_w / 1000u) + "K->4K";
    } else {
        out_fmt = is_xyze ? "Radiance XYZE" : "Radiance HDR";
    }
    return true;
}

void downscale_half_rgba_f32(std::vector<f32>& rgba, u32& w, u32& h) {
    const u32 nw = std::max(1u, w / 2u);
    const u32 nh = std::max(1u, h / 2u);
    std::vector<f32> dst(static_cast<usize>(nw) * nh * 4u);
    for (u32 y = 0; y < nh; ++y) {
        const u32 sy0 = std::min(y * 2u, h - 1u);
        const u32 sy1 = std::min(y * 2u + 1u, h - 1u);
        for (u32 x = 0; x < nw; ++x) {
            const u32 sx0 = std::min(x * 2u, w - 1u);
            const u32 sx1 = std::min(x * 2u + 1u, w - 1u);
            const usize i00 = (static_cast<usize>(sy0) * w + sx0) * 4u;
            const usize i10 = (static_cast<usize>(sy0) * w + sx1) * 4u;
            const usize i01 = (static_cast<usize>(sy1) * w + sx0) * 4u;
            const usize i11 = (static_cast<usize>(sy1) * w + sx1) * 4u;
            const usize o = (static_cast<usize>(y) * nw + x) * 4u;
            for (u32 c = 0; c < 4u; ++c) {
                dst[o + c] = 0.25f * (rgba[i00 + c] + rgba[i10 + c] + rgba[i01 + c] + rgba[i11 + c]);
            }
        }
    }
    rgba.swap(dst);
    w = nw;
    h = nh;
}

void analyze_hdri_lighting(const std::vector<f32>& rgba, u32 w, u32 h, HdriInfo& info) {
    // Scan upper hemisphere + horizon (y in [0..60%]) to locate the dominant directional key/sun hotspot
    const u32 sx = std::max(1u, w / 256u);
    const u32 sy = std::max(1u, h / 128u);
    f64 lum_sum = 0.0;
    f64 w_sum = 0.0;
    f32 peak_l = 0.0f;
    u32 best_x = w / 2u;
    u32 best_y = h / 4u;
    math::Vec3 best_col{1.0f, 0.96f, 0.90f};

    for (u32 y = 0; y < h; y += sy) {
        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h);
        const f32 elev = (0.5f - v) * math::kPi; // top (v=0) = +pi/2 (zenith), bottom (v=1) = -pi/2 (nadir)
        const f32 sin_theta = std::max(std::cos(elev), 0.05f);
        for (u32 x = 0; x < w; x += sx) {
            const usize idx = (static_cast<usize>(y) * w + x) * 4u;
            const f32 r = std::max(rgba[idx + 0], 0.0f);
            const f32 g = std::max(rgba[idx + 1], 0.0f);
            const f32 b = std::max(rgba[idx + 2], 0.0f);
            const f32 lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            lum_sum += static_cast<f64>(lum) * static_cast<f64>(sin_theta);
            w_sum += static_cast<f64>(sin_theta);
            if (elev > 0.06f && lum > peak_l) {
                peak_l = lum;
                best_x = x;
                best_y = y;
                const f32 inv_l = 1.0f / std::max(lum, 1e-4f);
                best_col = {std::clamp(r * inv_l, 0.35f, 1.35f),
                            std::clamp(g * inv_l, 0.35f, 1.35f),
                            std::clamp(b * inv_l, 0.35f, 1.35f)};
            }
        }
    }
    const f32 bu = (static_cast<f32>(best_x) + 0.5f) / static_cast<f32>(w);
    const f32 bv = (static_cast<f32>(best_y) + 0.5f) / static_cast<f32>(h);
    const f32 phi = (bu - 0.5f) * (2.0f * math::kPi);
    const f32 elev = (0.5f - bv) * math::kPi;
    const f32 ce = std::cos(elev);
    info.dominant_dir = math::normalize(math::Vec3{ce * std::cos(phi), std::max(std::sin(elev), 0.14f), ce * std::sin(phi)});
    // Normalize dominant color so max channel == 1.0
    const f32 cmax = std::max({best_col.x, best_col.y, best_col.z, 1e-4f});
    info.dominant_color = {best_col.x / cmax, best_col.y / cmax, best_col.z / cmax};
    info.peak_luminance = peak_l;
    info.avg_luminance = static_cast<f32>(lum_sum / std::max(w_sum, 1e-6));

    // Sky irradiance proxy: cosine-weighted upper hemisphere, each sample clamped to 8x the median so the
    // sun disc (handled by the directional light) does not count as sky.
    std::vector<f32> up_l;
    up_l.reserve(static_cast<usize>(w / sx + 1u) * static_cast<usize>(h / sy / 2u + 1u));
    for (u32 y = 0; y < h / 2u; y += sy) {
        for (u32 x = 0; x < w; x += sx) {
            const usize idx = (static_cast<usize>(y) * w + x) * 4u;
            up_l.push_back(std::max(0.2126f * rgba[idx] + 0.7152f * rgba[idx + 1] + 0.0722f * rgba[idx + 2], 0.0f));
        }
    }
    f32 median = 0.0f;
    if (!up_l.empty()) {
        std::vector<f32> tmp = up_l;
        std::nth_element(tmp.begin(), tmp.begin() + static_cast<std::ptrdiff_t>(tmp.size() / 2), tmp.end());
        median = tmp[tmp.size() / 2];
    }
    const f32 clamp_l = std::max(median * 8.0f, 1e-6f);
    f64 s_sum = 0.0, s_w = 0.0;
    usize k = 0;
    for (u32 y = 0; y < h / 2u; y += sy) {
        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h);
        const f32 row_elev = (0.5f - v) * math::kPi;
        const f32 wgt = std::max(std::sin(row_elev), 0.0f) * std::cos(row_elev); // cos(theta) * solid-angle row weight
        for (u32 x = 0; x < w; x += sx) {
            if (k >= up_l.size()) break;
            s_sum += static_cast<f64>(std::min(up_l[k++], clamp_l)) * wgt;
            s_w += wgt;
        }
    }
    info.sky_up_luminance = static_cast<f32>(s_sum / std::max(s_w, 1e-9));
}

} // namespace

bool is_hdri_extension(const std::filesystem::path& path) noexcept {
    const std::string ext = lower_ext(path);
    return ext == ".hdr" || ext == ".hdri" || ext == ".exr" || ext == ".pfm" ||
           ext == ".rgbe" || ext == ".pic" || ext == ".dds";
}

bool load_hdri_image(const std::filesystem::path& path, HdriImage& out, std::string* out_error, u32 max_width) {
    out = {};
    const std::string ext = lower_ext(path);
    std::vector<f32> rgba_f;
    u32 w = 0, h = 0;
    std::string fmt_label;
    bool ok = false;

    // Fast 64-bit Streaming Radiance HDR path FIRST (handles 4K/8K/16K/32K .hdr/.rgbe/.pic directly from disk
    // without loading 400+ MB files into RAM or hitting stb_image's 2 GB INT_MAX allocation ceiling!)
    if (is_radiance_magic(path)) {
        ok = decode_radiance_hdr_streaming(path, max_width, rgba_f, w, h, fmt_label, out_error);
        if (!ok) {
            return false;
        }
    }

    if (!ok) {
        std::vector<u8> bytes;
        if (!read_file_bytes(path, bytes, out_error)) {
            return false;
        }

        const bool is_exr_magic = bytes.size() >= 4 && read_u32_le(bytes.data()) == 0x01312F76u;
        const bool is_dds_magic = bytes.size() >= 4 && std::memcmp(bytes.data(), "DDS ", 4) == 0;
        const bool is_pfm_magic = bytes.size() >= 3 && bytes[0] == 'P' && (bytes[1] == 'F' || bytes[1] == 'f') &&
                                  std::isspace(static_cast<unsigned char>(bytes[2]));

        if (is_exr_magic || ext == ".exr") {
            ok = decode_exr(bytes, rgba_f, w, h, fmt_label, out_error);
        } else if (is_pfm_magic || ext == ".pfm") {
            ok = decode_pfm(bytes, rgba_f, w, h, fmt_label, out_error);
        } else if (is_dds_magic || ext == ".dds") {
            ok = decode_dds_hdr(bytes, rgba_f, w, h, fmt_label, out_error);
        } else if (bytes.size() <= 0x7FFFFFFFu) {
            // 16-bit PNG + 8-bit 360-deg JPG/PNG/TGA/BMP/PSD panoramas (plus fallback for non-magic HDR)
            const bool is_stbi_hdr = stbi_is_hdr_from_memory(bytes.data(), static_cast<int>(bytes.size())) != 0;
            const bool is_16bit = !is_stbi_hdr && stbi_is_16_bit_from_memory(bytes.data(), static_cast<int>(bytes.size())) != 0;
            int iw = 0, ih = 0, ic = 0;
            if (is_16bit) {
                stbi_us* px16 = stbi_load_16_from_memory(bytes.data(), static_cast<int>(bytes.size()), &iw, &ih, &ic, 4);
                if (px16 && iw > 0 && ih > 0) {
                    w = static_cast<u32>(iw);
                    h = static_cast<u32>(ih);
                    rgba_f.resize(static_cast<usize>(w) * h * 4u);
                    for (usize i = 0; i < rgba_f.size(); i += 4u) {
                        for (usize c = 0; c < 3u; ++c) {
                            const f32 s = static_cast<f32>(px16[i + c]) * (1.0f / 65535.0f);
                            rgba_f[i + c] = (s <= 0.04045f) ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
                        }
                        rgba_f[i + 3] = 1.0f;
                    }
                    stbi_image_free(px16);
                    fmt_label = "16-Bit Panorama";
                    ok = true;
                }
            } else {
                f32* pxf = stbi_loadf_from_memory(bytes.data(), static_cast<int>(bytes.size()), &iw, &ih, &ic, 4);
                if (pxf && iw > 0 && ih > 0) {
                    w = static_cast<u32>(iw);
                    h = static_cast<u32>(ih);
                    rgba_f.assign(pxf, pxf + static_cast<usize>(w) * h * 4u);
                    stbi_image_free(pxf);
                    fmt_label = is_stbi_hdr ? "Radiance HDR" : "360 Panorama (Linearized)";
                    ok = true;
                }
            }
            if (!ok && out_error) {
                *out_error = stbi_failure_reason() ? stbi_failure_reason() : "Unsupported HDRI image format";
            }
        }
    }

    if (!ok || w == 0 || h == 0 || rgba_f.empty()) {
        return false;
    }

    // Sanitize NaN/Inf/negative values before downscaling or GPU upload
    for (usize i = 0; i < rgba_f.size(); i += 4u) {
        for (usize c = 0; c < 3u; ++c) {
            f32 v = rgba_f[i + c];
            if (!std::isfinite(v) || v < 0.0f) v = 0.0f;
            else if (v > 65000.0f) v = 65000.0f;
            rgba_f[i + c] = v;
        }
        rgba_f[i + 3] = 1.0f;
    }

    // Keep giant 8K/16K EXR files fast & VRAM-friendly with energy-preserving 2x float box downscale
    while (max_width > 0u && w > max_width && w > 2u && h > 2u) {
        downscale_half_rgba_f32(rgba_f, w, h);
    }

    out.width = w;
    out.height = h;
    out.info.width = w;
    out.info.height = h;
    out.info.format_label = std::move(fmt_label);
    analyze_hdri_lighting(rgba_f, w, h, out.info);

    out.rgba16f.resize(static_cast<usize>(w) * h * 4u);
    for (usize i = 0; i < rgba_f.size(); ++i) {
        out.rgba16f[i] = float_to_half(rgba_f[i]);
    }
    NOVA_INFO("HDRI", "Loaded {} ({}x{}, peak {:.1f}x, avg {:.2f})",
              out.info.format_label, w, h, out.info.peak_luminance, out.info.avg_luminance);
    return true;
}

} // namespace nova::renderer
