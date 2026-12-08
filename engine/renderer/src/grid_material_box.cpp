#include "nova/renderer/grid_material_box.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

namespace nova::renderer {

namespace {

using math::Vec2;
using math::Vec3;
using math::Vec4;

[[nodiscard]] inline f32 fract_f(f32 x) noexcept { return x - std::floor(x); }
[[nodiscard]] inline f32 clamp01(f32 x) noexcept { return std::clamp(x, 0.0f, 1.0f); }
[[nodiscard]] inline f32 mix_f(f32 a, f32 b, f32 t) noexcept { return a + (b - a) * t; }
[[nodiscard]] inline Vec3 mix3(Vec3 a, Vec3 b, f32 t) noexcept {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}
[[nodiscard]] inline f32 smoothstep_f(f32 e0, f32 e1, f32 x) noexcept {
    const f32 denom = e1 - e0;
    if (std::abs(denom) < 1e-6f) return x >= e1 ? 1.0f : 0.0f;
    const f32 t = clamp01((x - e0) / denom);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] inline f32 mod_pos(f32 x, f32 m) noexcept {
    const f32 r = std::fmod(x, m);
    return (r < 0.0f) ? (r + m) : r;
}

[[nodiscard]] inline u8 to_u8(f32 v) noexcept {
    return static_cast<u8>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
}

[[nodiscard]] inline f32 linear_to_srgb(f32 c) noexcept {
    c = clamp01(c);
    return (c <= 0.0031308f) ? (12.92f * c) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

[[nodiscard]] inline f32 hash21(Vec2 p, Vec2 seed) noexcept {
    p = {p.x + seed.x, p.y + seed.y};
    Vec3 p3{fract_f(p.x * 0.1031f), fract_f(p.y * 0.1031f), fract_f(p.x * 0.1031f)};
    const f32 d = p3.x * (p3.y + 33.33f) + p3.y * (p3.z + 33.33f) + p3.z * (p3.x + 33.33f);
    p3 = {p3.x + d, p3.y + d, p3.z + d};
    return fract_f((p3.x + p3.y) * p3.z);
}

[[nodiscard]] inline Vec2 hash22(Vec2 p, Vec2 seed) noexcept {
    return {
        hash21(p, seed),
        hash21({p.x + 19.19f, p.y + 47.73f}, {seed.x * 1.37f + 5.1f, seed.y * 0.83f + 9.7f}),
    };
}

// Periodic smooth value noise wrapping at integer frequency `f` -> 100% seamless on [0, 1]^2.
[[nodiscard]] inline f32 vnoise(Vec2 uv, Vec2 f, Vec2 seed) noexcept {
    const Vec2 p{uv.x * f.x, uv.y * f.y};
    const Vec2 i{std::floor(p.x), std::floor(p.y)};
    const Vec2 fr{p.x - i.x, p.y - i.y};
    const Vec2 u{
        fr.x * fr.x * fr.x * (fr.x * (fr.x * 6.0f - 15.0f) + 10.0f),
        fr.y * fr.y * fr.y * (fr.y * (fr.y * 6.0f - 15.0f) + 10.0f),
    };
    const f32 x0 = mod_pos(i.x, f.x);
    const f32 x1 = mod_pos(i.x + 1.0f, f.x);
    const f32 y0 = mod_pos(i.y, f.y);
    const f32 y1 = mod_pos(i.y + 1.0f, f.y);
    const f32 a = hash21({x0, y0}, seed);
    const f32 b = hash21({x1, y0}, seed);
    const f32 c = hash21({x0, y1}, seed);
    const f32 d = hash21({x1, y1}, seed);
    return mix_f(mix_f(a, b, u.x), mix_f(c, d, u.x), u.y);
}

[[nodiscard]] inline f32 fbm(Vec2 uv, f32 base_freq, int octaves, Vec2 seed) noexcept {
    f32 sum = 0.0f;
    f32 amp = 0.5f;
    f32 norm = 0.0f;
    f32 freq = base_freq;
    for (int o = 0; o < octaves; ++o) {
        sum += amp * vnoise(uv, {freq, freq}, {seed.x + static_cast<f32>(o) * 17.3f, seed.y + static_cast<f32>(o) * 31.7f});
        norm += amp;
        freq *= 2.0f;
        amp *= 0.5f;
    }
    return norm > 0.0f ? (sum / norm) : 0.0f;
}

// Periodic Voronoi returning (F1, F2 - F1) for realistic branching cracks & chipped cells.
struct VoronoiResult {
    f32 f1 = 1.0f;
    f32 edge = 1.0f;
    f32 cell_id = 0.0f;
};

[[nodiscard]] inline VoronoiResult voronoi_periodic(Vec2 uv, f32 freq, Vec2 seed) noexcept {
    const Vec2 p{uv.x * freq, uv.y * freq};
    const Vec2 base{std::floor(p.x), std::floor(p.y)};
    const Vec2 frac{p.x - base.x, p.y - base.y};

    f32 d1 = 8.0f;
    f32 d2 = 8.0f;
    f32 best_id = 0.0f;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const Vec2 cell{mod_pos(base.x + static_cast<f32>(dx), freq),
                            mod_pos(base.y + static_cast<f32>(dy), freq)};
            const Vec2 jitter = hash22(cell, seed);
            const Vec2 diff{static_cast<f32>(dx) + jitter.x - frac.x,
                            static_cast<f32>(dy) + jitter.y - frac.y};
            const f32 dist = std::sqrt(diff.x * diff.x + diff.y * diff.y);
            if (dist < d1) {
                d2 = d1;
                d1 = dist;
                best_id = hash21(cell, {seed.x + 71.1f, seed.y + 13.7f});
            } else if (dist < d2) {
                d2 = dist;
            }
        }
    }
    return {d1, std::max(0.0f, d2 - d1), best_id};
}

// Crisp 5x7 bitmap glyph rasterizer for the "NOVA" / "ENGINE" lower-right watermark.
[[nodiscard]] inline bool sample_glyph_5x7(char ch, int gx, int gy) noexcept {
    if (gx < 0 || gx >= 5 || gy < 0 || gy >= 7) return false;
    // 7 rows of 5-bit masks (MSB = col 0)
    auto rows = [&]() -> std::array<u8, 7> {
        switch (ch) {
            case 'N': return {0x11, 0x19, 0x1D, 0x15, 0x17, 0x13, 0x11};
            case 'O': return {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
            case 'V': return {0x11, 0x11, 0x11, 0x11, 0x0A, 0x0A, 0x04};
            case 'A': return {0x04, 0x0A, 0x11, 0x11, 0x1F, 0x11, 0x11};
            case 'E': return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F};
            case 'G': return {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E};
            case 'I': return {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E};
            default:  return {0, 0, 0, 0, 0, 0, 0};
        }
    }();
    return ((rows[static_cast<usize>(gy)] >> (4 - gx)) & 1u) != 0u;
}

// Bilinear-filtered sample of a text string inside UV box [x0..x1] x [y0..y1] (y increases downward in UV).
[[nodiscard]] inline f32 sample_word_mask(Vec2 uv, std::string_view word,
                                          f32 x0, f32 y0, f32 x1, f32 y1, f32 spacing = 1.5f) noexcept {
    if (word.empty() || uv.x < x0 || uv.x > x1 || uv.y < y0 || uv.y > y1) return 0.0f;
    const f32 total_cols = static_cast<f32>(word.size()) * (5.0f + spacing) - spacing;
    const f32 fx = ((uv.x - x0) / (x1 - x0)) * total_cols;
    const f32 fy = ((uv.y - y0) / (y1 - y0)) * 7.0f;

    auto eval_pt = [&](f32 px, f32 py) -> f32 {
        const int gy = static_cast<int>(std::floor(py));
        if (gy < 0 || gy >= 7) return 0.0f;
        const f32 stride = 5.0f + spacing;
        const int ci = static_cast<int>(std::floor(px / stride));
        if (ci < 0 || ci >= static_cast<int>(word.size())) return 0.0f;
        const f32 local_x = px - static_cast<f32>(ci) * stride;
        const int gx = static_cast<int>(std::floor(local_x));
        if (gx < 0 || gx >= 5) return 0.0f;
        return sample_glyph_5x7(word[static_cast<usize>(ci)], gx, gy) ? 1.0f : 0.0f;
    };

    // 4-tap subpixel anti-aliasing for crisp legible text at 512/1024px
    constexpr f32 kOff = 0.22f;
    return 0.25f * (eval_pt(fx - kOff, fy - kOff) + eval_pt(fx + kOff, fy - kOff) +
                    eval_pt(fx - kOff, fy + kOff) + eval_pt(fx + kOff, fy + kOff));
}

[[nodiscard]] inline f32 srgb_to_linear(f32 c) noexcept {
    c = clamp01(c);
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] inline Vec3 srgb3_to_linear(Vec3 c) noexcept {
    return {srgb_to_linear(c.x), srgb_to_linear(c.y), srgb_to_linear(c.z)};
}

// Exact hash/noise/FBM from NOVA Engine - Grid Material Box (4K PBR).html
[[nodiscard]] inline f32 h21_4k(Vec2 p, f32 s) noexcept {
    Vec3 q{fract_f(p.x * 0.1031f + s * 0.37f),
           fract_f(p.y * 0.1031f + s * 0.37f),
           fract_f(p.x * 0.1031f + s * 0.37f)};
    const f32 d = q.x * (q.y + 33.33f) + q.y * (q.z + 33.33f) + q.z * (q.x + 33.33f);
    q = {q.x + d, q.y + d, q.z + d};
    return fract_f((q.x + q.y) * q.z);
}

[[nodiscard]] inline f32 vn_4k(Vec2 u, f32 f, f32 s) noexcept {
    const Vec2 x{u.x * f, u.y * f};
    const Vec2 i{std::floor(x.x), std::floor(x.y)};
    const Vec2 r{x.x - i.x, x.y - i.y};
    const Vec2 w{r.x * r.x * (3.0f - 2.0f * r.x), r.y * r.y * (3.0f - 2.0f * r.y)};
    const f32 x0 = mod_pos(i.x, f), x1 = mod_pos(i.x + 1.0f, f);
    const f32 y0 = mod_pos(i.y, f), y1 = mod_pos(i.y + 1.0f, f);
    const f32 a = h21_4k({x0, y0}, s);
    const f32 b = h21_4k({x1, y0}, s);
    const f32 c = h21_4k({x0, y1}, s);
    const f32 d = h21_4k({x1, y1}, s);
    return mix_f(mix_f(a, b, w.x), mix_f(c, d, w.x), w.y);
}

[[nodiscard]] inline f32 fbm_4k(Vec2 u, f32 f, f32 s, int octaves) noexcept {
    f32 t = 0.0f;
    f32 a = 0.5f;
    f32 norm = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        t += a * vn_4k(u, f, s + static_cast<f32>(i));
        norm += a;
        f *= 2.0f;
        a *= 0.5f;
    }
    return norm > 0.0f ? (t / norm) : 0.0f;
}

struct SampledTexel {
    Vec3 albedo_lin{0.18f, 0.19f, 0.20f};
    f32 height = 0.55f;
    f32 roughness = 0.56f;
    f32 ao = 0.92f;
    f32 metallic = 0.04f;
    Vec3 emissive_lin{0.0f, 0.0f, 0.0f};
};

// High-precision 4K PBR Grid Material evaluator (ported directly from NOVA Engine - Grid Material Box 4K PBR shader).
// 100% seamless tileable on [0, 1]^2 for modular boxes, floors, and architectural surfaces.
[[nodiscard]] SampledTexel evaluate_grid_box_texel(Vec2 uv, const GridBoxConfig& cfg) noexcept {
    const f32 u = fract_f(uv.x);
    const f32 v = fract_f(uv.y);
    const Vec2 p{u, v};

    // Quality controls octave depth & 128x micro-grain detail (0=Fast 3 oct, 1=High 4 oct, 2=Ultra 4K 5 oct + micro)
    const int oct = (cfg.quality == 0u) ? 3 : ((cfg.quality == 1u) ? 4 : 5);
    const bool use_micro = (cfg.quality >= 1u);
    const f32 seed_off = static_cast<f32>(cfg.seed > 0u ? (cfg.seed - 1u) : 0u) * 19.7f;

    // Exact variant parameter table from the 4K PBR specification (+ Cracked/Broken/Paint extensions)
    Vec3 base_col{0.15f, 0.155f, 0.165f};
    Vec3 under_col{0.55f, 0.55f, 0.57f};
    f32 v_wear = 0.90f, v_rust = 0.0f, v_moss = 0.0f, v_met = 0.0f, v_glow = 0.0f, v_conc = 0.0f;
    f32 v_crack_boost = 1.0f, v_hole_boost = 1.0f, v_paint = 0.0f;

    switch (cfg.variant) {
        case GridBoxVariant::Clean:
            base_col = {0.17f, 0.175f, 0.185f}; under_col = {0.55f, 0.55f, 0.57f};
            v_wear = 0.15f; v_crack_boost = 0.15f; v_hole_boost = 0.10f;
            break;
        case GridBoxVariant::Worn:
            base_col = {0.15f, 0.155f, 0.165f}; under_col = {0.55f, 0.55f, 0.57f};
            v_wear = 0.90f;
            break;
        case GridBoxVariant::Cracked:
            base_col = {0.18f, 0.18f, 0.185f}; under_col = {0.48f, 0.47f, 0.46f};
            v_wear = 0.55f; v_crack_boost = 2.60f; v_hole_boost = 1.25f;
            break;
        case GridBoxVariant::Broken:
            base_col = {0.22f, 0.21f, 0.20f}; under_col = {0.46f, 0.44f, 0.41f};
            v_wear = 1.00f; v_crack_boost = 3.20f; v_hole_boost = 2.80f;
            break;
        case GridBoxVariant::Mossy:
            base_col = {0.27f, 0.29f, 0.29f}; under_col = {0.50f, 0.50f, 0.50f};
            v_wear = 0.50f; v_moss = 1.0f;
            break;
        case GridBoxVariant::Paint:
            base_col = {0.17f, 0.18f, 0.19f}; under_col = {0.55f, 0.55f, 0.57f};
            v_wear = 0.45f; v_paint = 1.0f;
            break;
        case GridBoxVariant::Rusty:
            base_col = {0.30f, 0.17f, 0.11f}; under_col = {0.50f, 0.26f, 0.12f};
            v_wear = 0.70f; v_rust = 1.0f;
            break;
        case GridBoxVariant::Concrete:
            base_col = {0.52f, 0.52f, 0.50f}; under_col = {0.40f, 0.40f, 0.39f};
            v_wear = 0.45f; v_conc = 1.0f;
            break;
        case GridBoxVariant::Metal:
            base_col = {0.15f, 0.17f, 0.21f}; under_col = {0.50f, 0.52f, 0.56f};
            v_wear = 0.30f; v_met = 0.85f;
            break;
        case GridBoxVariant::SciFi:
            base_col = {0.07f, 0.09f, 0.13f}; under_col = {0.30f, 0.35f, 0.40f};
            v_wear = 0.10f; v_met = 0.60f; v_glow = 1.0f;
            break;
        default:
            break;
    }

    // Blend user Wear & Damage sliders smoothly around the variant's baseline
    const f32 eff_wear = clamp01(v_wear * (0.45f + 1.10f * clamp01(cfg.wear)));
    const f32 eff_dmg  = clamp01(0.45f + 1.10f * clamp01(cfg.damage));

    // ---- surf(uv) from 4K PBR HTML shader ----
    const f32 fdivs = static_cast<f32>(std::clamp(cfg.grid_density, 2u, 32u));
    const Vec2 f_sub{fract_f(u * fdivs), fract_f(v * fdivs)};
    const f32 dS = std::min(std::min(f_sub.x, 1.0f - f_sub.x), std::min(f_sub.y, 1.0f - f_sub.y));
    const Vec2 q_maj{fract_f(u * 2.0f), fract_f(v * 2.0f)};
    const f32 dM = std::min(std::min(q_maj.x, 1.0f - q_maj.x), std::min(q_maj.y, 1.0f - q_maj.y)) * 0.5f;
    const f32 a_edge = std::min(u, 1.0f - u);
    const f32 b_edge = std::min(v, 1.0f - v);
    const f32 ed = 1.0f - smoothstep_f(0.0f, 0.012f, std::min(a_edge, b_edge));

    const f32 n1  = fbm_4k(p, 4.0f,   11.0f + seed_off, oct);
    const f32 n2  = fbm_4k(p, 6.0f,   53.0f + seed_off, oct);
    const f32 n4  = fbm_4k(p, 3.0f,  171.0f + seed_off, oct);
    const f32 n3  = fbm_4k(p, 16.0f,  97.0f + seed_off, oct);
    const f32 mic = use_micro ? fbm_4k(p, 128.0f, 3.0f + seed_off, std::max(2, oct - 1)) : 0.5f;

    const f32 wr = smoothstep_f(0.52f, 0.70f, n2) * eff_wear;
    const f32 cr_w = 0.007f * std::clamp(v_crack_boost * eff_dmg, 0.25f, 3.2f);
    const f32 cr_gate = (v_crack_boost > 1.5f) ? 0.44f : 0.64f;
    const f32 cr = (1.0f - smoothstep_f(0.002f, cr_w, std::abs(n1 - 0.5f))) * (n4 >= cr_gate ? 1.0f : 0.0f) *
                   clamp01(v_crack_boost * eff_dmg);
    const f32 ho_lo = (v_hole_boost > 1.5f) ? 0.64f : 0.78f;
    const f32 ho = smoothstep_f(ho_lo, ho_lo + 0.06f, n4) * eff_wear * clamp01(v_hole_boost * eff_dmg);

    const f32 bk = cfg.nova_orange_accents
                       ? std::min(1.0f, ((a_edge <= 0.15f && b_edge <= 0.034f) ? 1.0f : 0.0f) +
                                            ((a_edge <= 0.034f && b_edge <= 0.15f) ? 1.0f : 0.0f))
                       : 0.0f;
    const Vec2 qp{std::min(q_maj.x, 1.0f - q_maj.x), std::min(q_maj.y, 1.0f - q_maj.y)};
    const f32 rdx = qp.x - 0.045f, rdy = qp.y - 0.045f;
    const f32 rv = (1.0f - smoothstep_f(0.012f, 0.020f, std::sqrt(rdx * rdx + rdy * rdy))) *
                   ((a_edge <= 0.20f && b_edge <= 0.20f) ? 1.0f : 0.0f);

    const f32 h = 0.62f
                - (1.0f - smoothstep_f(0.0f, 0.03f, dM)) * 0.12f
                - ed * 0.22f
                + n3 * 0.02f
                + mic * (0.012f + v_conc * 0.08f)
                + rv * 0.14f
                - (wr * 0.18f + cr * 0.35f + ho * 0.30f) * (1.0f - bk)
                + bk * 0.10f;

    // ---- PBR maps from 4K PBR HTML shader ----
    const f32 lineS = (1.0f - smoothstep_f(0.0f, 0.018f, dS)) * (1.0f - ed);
    const f32 lineM = 1.0f - smoothstep_f(0.0f, 0.008f, dM);

    const f32 ao = clamp01(0.55f + 0.45f * smoothstep_f(0.0f, 0.04f, dM + 0.01f) - ed * 0.15f - cr * 0.50f - ho * 0.40f);
    f32 rg = std::clamp(0.30f + 0.10f * n3 + wr * 0.20f - lineM * 0.12f - ed * 0.10f, 0.05f, 1.0f);
    if (v_conc > 0.5f) rg = 0.85f;
    f32 mt = clamp01(std::max(v_met, 0.55f + wr * 0.35f + ed * 0.40f));
    if (v_conc > 0.5f) mt = 0.0f;
    if (v_rust > 0.5f) mt *= 0.5f;

    // ---- Albedo (sRGB space as authored in the HTML shader) ----
    Vec3 c = base_col * (0.94f + 0.10f * n3);
    c = mix3(c, under_col, wr * 0.80f);
    if (v_rust > 0.5f) {
        c = mix3(c, Vec3{0.55f, 0.25f, 0.10f} * (0.70f + 0.50f * n3), smoothstep_f(0.45f, 0.70f, n4 + n1 * 0.30f));
    }
    if (v_moss > 0.5f) {
        const f32 moss_m = std::min(1.0f, smoothstep_f(0.42f, 0.68f, n1) *
                                              (0.55f + ed + 0.85f * (1.0f - smoothstep_f(0.0f, 0.06f, dS))));
        c = mix3(c, Vec3{0.20f, 0.42f, 0.08f} * (0.70f + n3 * 0.60f), moss_m);
        rg = mix_f(rg, 0.90f, moss_m);
        mt *= (1.0f - moss_m * 0.85f);
    }
    if (v_paint > 0.5f) {
        const f32 band = smoothstep_f(0.34f, 0.36f, v) * (1.0f - smoothstep_f(0.64f, 0.66f, v));
        const f32 intact = smoothstep_f(0.32f + wr * 0.25f, 0.44f + wr * 0.25f, n3);
        const f32 pm = band * intact;
        c = mix3(c, Vec3{0.86f, 0.64f, 0.10f} * (0.90f + 0.16f * n3), pm * 0.92f);
        rg = mix_f(rg, 0.32f, pm);
        mt *= (1.0f - pm * 0.90f);
    }

    const Vec3 lc = (v_glow > 0.5f) ? Vec3{0.10f, 0.80f, 1.00f} : Vec3{0.75f, 0.77f, 0.80f};
    c = mix3(c, lc, std::max(lineS * 0.22f, lineM * 0.90f));
    c = mix3(c, {0.60f, 0.60f, 0.60f}, rv * 0.60f);

    const f32 chip = ((n3 >= 0.55f) && (wr >= 0.40f)) ? 0.80f : 0.0f;
    const Vec3 org = (v_glow > 0.5f) ? Vec3{0.02f, 0.38f, 0.58f} : cfg.accent_color;
    c = mix3(c, org, bk * (1.0f - chip));

    // Bottom-right diagonal hazard stripes (exact HTML coordinates, y=0 top or flipped cleanly)
    if (cfg.show_hazard_stripes && cfg.nova_orange_accents &&
        v > 0.935f && v < 0.985f && u > 0.55f && u < 0.93f) {
        c = (fract_f((u + v) * 46.0f) < 0.5f) ? mix3(c, org, 1.0f - chip) : Vec3{0.05f, 0.05f, 0.05f};
    }

    // Center metric crosshair '+'
    if (cfg.show_crosshair &&
        ((std::abs(u - 0.5f) < 0.0018f && std::abs(v - 0.5f) < 0.030f) ||
         (std::abs(v - 0.5f) < 0.0018f && std::abs(u - 0.5f) < 0.030f))) {
        c = (v_glow > 0.5f) ? Vec3{0.25f, 0.92f, 1.00f} : Vec3{0.85f, 0.85f, 0.85f};
    }

    // Optional crisp "NOVA ENGINE" stencil watermark in lower-right quadrant
    if (cfg.show_watermark) {
        const f32 m_nova   = sample_word_mask(p, "NOVA",   0.61f, 0.70f, 0.89f, 0.785f, 1.2f);
        const f32 m_engine = sample_word_mask(p, "ENGINE", 0.625f, 0.80f, 0.875f, 0.842f, 1.8f);
        const f32 wm = clamp01(m_nova + m_engine * 0.85f) * clamp01(0.86f - wr * 0.30f);
        if (wm > 0.01f) {
            c = mix3(c, (v_glow > 0.5f) ? Vec3{0.35f, 0.92f, 1.00f} : Vec3{0.82f, 0.84f, 0.86f}, wm * 0.80f);
        }
    }

    c = c * clamp01(1.0f - 0.50f * cr - 0.50f * ho);

    SampledTexel out{};
    out.albedo_lin = srgb3_to_linear(c);
    out.height     = clamp01(h);
    out.roughness  = std::clamp(rg, 0.05f, 0.98f);
    out.ao         = std::clamp(ao, 0.10f, 1.0f);
    out.metallic   = clamp01(mt);
    if (v_glow > 0.5f) {
        const f32 em_mask = clamp01(lineM * 0.90f + bk * 0.75f + lineS * 0.15f);
        out.emissive_lin = Vec3{0.04f, 0.65f, 0.96f} * em_mask;
    }
    return out;
}

// Helper: build one face (or subset of faces) of the watertight beveled metric box.
// Face indices: 0=+Z (Front), 1=-Z (Back), 2=+X (Right), 3=-X (Left), 4=+Y (Top), 5=-Y (Bottom).
void append_beveled_face(MeshData& out, u32 face_idx, const GridBoxConfig& cfg, bool centered) {
    const f32 sx = std::max(cfg.size.x, 0.05f);
    const f32 sy = std::max(cfg.size.y, 0.05f);
    const f32 sz = std::max(cfg.size.z, 0.05f);
    const f32 hx = sx * 0.5f;
    const f32 hy = sy * 0.5f;
    const f32 hz = sz * 0.5f;
    const f32 y_off = centered ? 0.0f : hy;

    const f32 max_b = std::min({hx, hy, hz}) * 0.32f;
    const f32 b = std::clamp(cfg.bevel, 0.0f, max_b);
    const Vec3 ih{hx - b, hy - b, hz - b};

    // Per-face orthonormal basis: right (U+), up (V+ going downward for top-left UV origin), normal (outward)
    struct FaceDef {
        Vec3 n, u_axis, v_axis;
        f32 half_u, half_v, half_n;
    };
    const FaceDef faces[6] = {
        {{ 0,  0,  1}, { 1,  0,  0}, { 0, -1,  0}, hx, hy, hz}, // 0: +Z Front
        {{ 0,  0, -1}, {-1,  0,  0}, { 0, -1,  0}, hx, hy, hz}, // 1: -Z Back
        {{ 1,  0,  0}, { 0,  0, -1}, { 0, -1,  0}, hz, hy, hx}, // 2: +X Right
        {{-1,  0,  0}, { 0,  0,  1}, { 0, -1,  0}, hz, hy, hx}, // 3: -X Left
        {{ 0,  1,  0}, { 1,  0,  0}, { 0,  0,  1}, hx, hz, hy}, // 4: +Y Top
        {{ 0, -1,  0}, { 1,  0,  0}, { 0,  0, -1}, hx, hz, hy}, // 5: -Y Bottom
    };
    const FaceDef& fd = faces[face_idx % 6u];

    // 1D parameter stations along each face axis: sharp box = 2 points; beveled box = 6 points (2-segment smooth bevel)
    std::vector<f32> su, sv;
    if (b <= 1e-4f) {
        su = {-fd.half_u, fd.half_u};
        sv = {-fd.half_v, fd.half_v};
    } else {
        const f32 iu = fd.half_u - b;
        const f32 iv = fd.half_v - b;
        su = {-fd.half_u, -iu - b * 0.5f, -iu, iu, iu + b * 0.5f, fd.half_u};
        sv = {-fd.half_v, -iv - b * 0.5f, -iv, iv, iv + b * 0.5f, fd.half_v};
    }

    const f32 uv_scale_u = (cfg.world_lock_uv ? (fd.half_u * 2.0f) : 1.0f) * std::max(cfg.uv_tile.x, 0.05f);
    const f32 uv_scale_v = (cfg.world_lock_uv ? (fd.half_v * 2.0f) : 1.0f) * std::max(cfg.uv_tile.y, 0.05f);

    const u32 nu = static_cast<u32>(su.size());
    const u32 nv = static_cast<u32>(sv.size());
    const u32 base_v = static_cast<u32>(out.vertices.size());
    out.vertices.reserve(out.vertices.size() + static_cast<usize>(nu) * nv);

    for (u32 j = 0; j < nv; ++j) {
        for (u32 i = 0; i < nu; ++i) {
            const f32 lu = su[i];
            const f32 lv = sv[j];
            const Vec3 p_raw = fd.n * fd.half_n + fd.u_axis * lu + fd.v_axis * lv;

            Vec3 pos = p_raw;
            Vec3 nrm = fd.n;
            if (b > 1e-4f) {
                const Vec3 c{
                    std::clamp(p_raw.x, -ih.x, ih.x),
                    std::clamp(p_raw.y, -ih.y, ih.y),
                    std::clamp(p_raw.z, -ih.z, ih.z),
                };
                const Vec3 d = p_raw - c;
                const f32 dl = math::length(d);
                if (dl > 1e-6f) {
                    nrm = d * (1.0f / dl);
                    pos = c + nrm * b;
                }
            }
            pos.y += y_off;

            // Gram-Schmidt orthogonalized tangent matching +U direction
            Vec3 tan = fd.u_axis - nrm * math::dot(fd.u_axis, nrm);
            const f32 tl = math::length(tan);
            tan = (tl > 1e-5f) ? (tan * (1.0f / tl)) : fd.u_axis;
            // Handedness check: cross(N, T) vs V_axis (remember UV v increases along +v_axis)
            const Vec3 bitan_expected = fd.v_axis;
            const f32 sign = (math::dot(math::cross(nrm, tan), bitan_expected) >= 0.0f) ? 1.0f : -1.0f;

            const f32 u01 = (lu + fd.half_u) / (fd.half_u * 2.0f);
            const f32 v01 = (lv + fd.half_v) / (fd.half_v * 2.0f);

            Vertex vert{};
            vert.position = pos;
            vert.normal   = nrm;
            vert.color    = {1.0f, 1.0f, 1.0f, 1.0f};
            vert.uv       = {u01 * uv_scale_u, v01 * uv_scale_v};
            vert.tangent  = {tan.x, tan.y, tan.z, sign};
            out.vertices.push_back(vert);
        }
    }

    // Winding order: ensure CCW outward-facing triangles relative to fd.n
    const bool flip_wind = (math::dot(math::cross(fd.u_axis, fd.v_axis), fd.n) < 0.0f);
    out.indices.reserve(out.indices.size() + static_cast<usize>(nu - 1u) * (nv - 1u) * 6u);
    for (u32 j = 0; j + 1u < nv; ++j) {
        for (u32 i = 0; i + 1u < nu; ++i) {
            const u32 a = base_v + j * nu + i;
            const u32 b_idx = a + 1u;
            const u32 c = a + nu;
            const u32 d = c + 1u;
            if (!flip_wind) {
                out.indices.push_back(a); out.indices.push_back(b_idx); out.indices.push_back(d);
                out.indices.push_back(a); out.indices.push_back(d);     out.indices.push_back(c);
            } else {
                out.indices.push_back(a); out.indices.push_back(d);     out.indices.push_back(b_idx);
                out.indices.push_back(a); out.indices.push_back(c);     out.indices.push_back(d);
            }
        }
    }
}

} // namespace

MeshData make_grid_box_mesh(const GridBoxConfig& cfg, bool centered) {
    MeshData mesh;
    for (u32 f = 0; f < 6u; ++f) {
        append_beveled_face(mesh, f, cfg, centered);
    }
    return mesh;
}

std::vector<MeshData> make_grid_box_slot_meshes(const GridBoxConfig& cfg, bool centered) {
    if (cfg.slot_mode == GridBoxSlotMode::Unified) {
        return {make_grid_box_mesh(cfg, centered)};
    }
    if (cfg.slot_mode == GridBoxSlotMode::TopSidesBottom) {
        std::vector<MeshData> out(3);
        append_beveled_face(out[0], 4u, cfg, centered); // Top (+Y)
        append_beveled_face(out[1], 0u, cfg, centered); // +Z
        append_beveled_face(out[1], 1u, cfg, centered); // -Z
        append_beveled_face(out[1], 2u, cfg, centered); // +X
        append_beveled_face(out[1], 3u, cfg, centered); // -X
        append_beveled_face(out[2], 5u, cfg, centered); // Bottom (-Y)
        return out;
    }
    std::vector<MeshData> out(6);
    for (u32 f = 0; f < 6u; ++f) {
        append_beveled_face(out[f], f, cfg, centered);
    }
    return out;
}

GridBoxPbrMaps make_grid_box_maps(const GridBoxConfig& cfg) {
    const u32 res = std::clamp(cfg.resolution, 64u, 4096u);
    const usize px_count = static_cast<usize>(res) * res;

    GridBoxPbrMaps out{};
    auto init_img = [&](ImageData& img) {
        img.width = res;
        img.height = res;
        img.rgba.resize(px_count * 4u);
    };
    init_img(out.albedo);
    init_img(out.normal);
    init_img(out.height);
    init_img(out.roughness);
    init_img(out.ao);
    init_img(out.metallic);
    init_img(out.metallic_roughness);
    init_img(out.emissive);
    out.has_emissive = (cfg.variant == GridBoxVariant::SciFi);

    std::vector<f32> height_buf(px_count, 0.5f);

    const u32 hw = std::max(1u, std::thread::hardware_concurrency());
    const u32 n_threads = std::min(hw, std::max(1u, res / 32u));

    auto pass_eval = [&](u32 y0, u32 y1) {
        const f32 inv_res = 1.0f / static_cast<f32>(res);
        for (u32 y = y0; y < y1; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) * inv_res;
            for (u32 x = 0; x < res; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) * inv_res;
                const SampledTexel s = evaluate_grid_box_texel({u, v}, cfg);
                const usize idx = static_cast<usize>(y) * res + x;
                const usize o = idx * 4u;

                height_buf[idx] = s.height;

                // Albedo (sRGB)
                out.albedo.rgba[o + 0u] = to_u8(linear_to_srgb(s.albedo_lin.x));
                out.albedo.rgba[o + 1u] = to_u8(linear_to_srgb(s.albedo_lin.y));
                out.albedo.rgba[o + 2u] = to_u8(linear_to_srgb(s.albedo_lin.z));
                out.albedo.rgba[o + 3u] = 255u;

                // Height (linear grayscale)
                const u8 hu = to_u8(s.height);
                out.height.rgba[o + 0u] = hu;
                out.height.rgba[o + 1u] = hu;
                out.height.rgba[o + 2u] = hu;
                out.height.rgba[o + 3u] = 255u;

                // Roughness (linear grayscale)
                const u8 ru = to_u8(s.roughness);
                out.roughness.rgba[o + 0u] = ru;
                out.roughness.rgba[o + 1u] = ru;
                out.roughness.rgba[o + 2u] = ru;
                out.roughness.rgba[o + 3u] = 255u;

                // AO + POM Cavity (blend AO with height cavity so NOVA Steep POM tracks cracks & grooves!)
                const f32 ao_pom = clamp01(s.ao * 0.72f + s.height * 0.28f + 0.08f);
                const u8 au = to_u8(ao_pom);
                out.ao.rgba[o + 0u] = au;
                out.ao.rgba[o + 1u] = au;
                out.ao.rgba[o + 2u] = au;
                out.ao.rgba[o + 3u] = 255u;

                // Metallic (linear grayscale)
                const u8 mu = to_u8(s.metallic);
                out.metallic.rgba[o + 0u] = mu;
                out.metallic.rgba[o + 1u] = mu;
                out.metallic.rgba[o + 2u] = mu;
                out.metallic.rgba[o + 3u] = 255u;

                // Packed glTF ORM (R=AO, G=Roughness, B=Metallic, A=255)
                out.metallic_roughness.rgba[o + 0u] = au;
                out.metallic_roughness.rgba[o + 1u] = ru;
                out.metallic_roughness.rgba[o + 2u] = mu;
                out.metallic_roughness.rgba[o + 3u] = 255u;

                // Emissive (sRGB)
                out.emissive.rgba[o + 0u] = to_u8(linear_to_srgb(s.emissive_lin.x));
                out.emissive.rgba[o + 1u] = to_u8(linear_to_srgb(s.emissive_lin.y));
                out.emissive.rgba[o + 2u] = to_u8(linear_to_srgb(s.emissive_lin.z));
                out.emissive.rgba[o + 3u] = 255u;
            }
        }
    };

    if (n_threads <= 1u) {
        pass_eval(0u, res);
    } else {
        std::vector<std::thread> workers;
        workers.reserve(n_threads);
        const u32 rows_per = (res + n_threads - 1u) / n_threads;
        for (u32 t = 0; t < n_threads; ++t) {
            const u32 y0 = t * rows_per;
            const u32 y1 = std::min(res, y0 + rows_per);
            if (y0 < y1) workers.emplace_back(pass_eval, y0, y1);
        }
        for (auto& w : workers) w.join();
    }

    // Pass 2: Seamless 3x3 Sobel Tangent-Space Normal Map from height_buf (calibrated to 4K PBR HTML shader 14.0*N/4096)
    const f32 n_strength = std::clamp(cfg.normal_strength, 0.0f, 3.0f) * 14.0f * (static_cast<f32>(res) / 4096.0f) * 2.0f;
    auto pass_normal = [&](u32 y0, u32 y1) {
        auto h_at = [&](int x, int y) -> f32 {
            const u32 wx = static_cast<u32>((x + static_cast<int>(res)) % static_cast<int>(res));
            const u32 wy = static_cast<u32>((y + static_cast<int>(res)) % static_cast<int>(res));
            return height_buf[static_cast<usize>(wy) * res + wx];
        };
        for (u32 y = y0; y < y1; ++y) {
            const int iy = static_cast<int>(y);
            for (u32 x = 0; x < res; ++x) {
                const int ix = static_cast<int>(x);
                const f32 tl = h_at(ix - 1, iy - 1);
                const f32 t  = h_at(ix,     iy - 1);
                const f32 tr = h_at(ix + 1, iy - 1);
                const f32 l  = h_at(ix - 1, iy);
                const f32 r  = h_at(ix + 1, iy);
                const f32 bl = h_at(ix - 1, iy + 1);
                const f32 b  = h_at(ix,     iy + 1);
                const f32 br = h_at(ix + 1, iy + 1);

                const f32 dx = ((tr + 2.0f * r + br) - (tl + 2.0f * l + bl)) * 0.125f * n_strength;
                const f32 dy = ((bl + 2.0f * b + br) - (tl + 2.0f * t + tr)) * 0.125f * n_strength;
                Vec3 n = math::normalize(Vec3{-dx, -dy, 1.0f});
                const usize o = (static_cast<usize>(y) * res + x) * 4u;
                out.normal.rgba[o + 0u] = to_u8(n.x * 0.5f + 0.5f);
                out.normal.rgba[o + 1u] = to_u8(n.y * 0.5f + 0.5f);
                out.normal.rgba[o + 2u] = to_u8(n.z * 0.5f + 0.5f);
                out.normal.rgba[o + 3u] = 255u;
            }
        }
    };

    if (n_threads <= 1u) {
        pass_normal(0u, res);
    } else {
        std::vector<std::thread> workers;
        workers.reserve(n_threads);
        const u32 rows_per = (res + n_threads - 1u) / n_threads;
        for (u32 t = 0; t < n_threads; ++t) {
            const u32 y0 = t * rows_per;
            const u32 y1 = std::min(res, y0 + rows_per);
            if (y0 < y1) workers.emplace_back(pass_normal, y0, y1);
        }
        for (auto& w : workers) w.join();
    }

    return out;
}

ImageData make_grid_box_tile_preview(const GridBoxConfig& cfg, u32 tiles, u32 tile_px) {
    tiles = std::clamp(tiles, 1u, 8u);
    tile_px = std::clamp(tile_px, 32u, 256u);
    ImageData strip{};
    strip.width = tiles * tile_px;
    strip.height = tile_px;
    strip.rgba.resize(static_cast<usize>(strip.width) * strip.height * 4u, 255u);

    const f32 inv = 1.0f / static_cast<f32>(tile_px);
    for (u32 ti = 0; ti < tiles; ++ti) {
        GridBoxConfig tc = cfg;
        // Progressive wear/damage sweep across the 5 tiles (just like the concept Tile Preview strip!)
        const f32 frac = (tiles > 1u) ? (static_cast<f32>(ti) / static_cast<f32>(tiles - 1u)) : 0.5f;
        tc.seed   = cfg.seed + ti * 7u;
        tc.wear   = clamp01(cfg.wear * (0.45f + 0.85f * frac));
        tc.damage = clamp01(cfg.damage * (0.25f + 1.10f * frac));
        tc.show_watermark = false; // clean tile inspection strip
        for (u32 y = 0; y < tile_px; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) * inv;
            for (u32 x = 0; x < tile_px; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) * inv;
                const SampledTexel s = evaluate_grid_box_texel({u, v}, tc);
                // Subtle diffuse directional shade from height + emissive glow so tiles pop cleanly in UI
                const Vec3 col = s.albedo_lin * (0.72f + 0.42f * s.ao) + s.emissive_lin * 0.9f;
                const u32 sx = ti * tile_px + x;
                const usize o = (static_cast<usize>(y) * strip.width + sx) * 4u;
                strip.rgba[o + 0u] = to_u8(linear_to_srgb(col.x));
                strip.rgba[o + 1u] = to_u8(linear_to_srgb(col.y));
                strip.rgba[o + 2u] = to_u8(linear_to_srgb(col.z));
                strip.rgba[o + 3u] = 255u;
            }
        }
    }
    return strip;
}

} // namespace nova::renderer
