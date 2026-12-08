#include "nova/renderer/image_compare.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

#define CHECK(cond, ...)                                                                                   \
    do {                                                                                                   \
        if (!(cond)) {                                                                                     \
            std::fprintf(stderr, "FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);                          \
            std::fprintf(stderr, __VA_ARGS__);                                                             \
            std::fprintf(stderr, "\n");                                                                    \
            std::exit(1);                                                                                  \
        }                                                                                                  \
    } while (0)

using namespace nova;
using namespace nova::renderer::imgcmp;

namespace {

// A small synthetic "render": gradient sky, a lit sphere with a shadowed side, a bright highlight, texture.
ImageRGB make_scene(u32 w, u32 h, bool linear_hdr) {
    ImageRGB img{w, h, std::vector<f32>(static_cast<usize>(w) * h * 3)};
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w);
            const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h);
            f32 r = 0.25f + 0.3f * v, g = 0.35f + 0.25f * v, b = 0.55f + 0.2f * v;
            const f32 dx = u - 0.5f, dy = v - 0.55f;
            const f32 d2 = dx * dx + dy * dy;
            if (d2 < 0.08f) {
                const f32 nz = std::sqrt(std::max(0.0f, 1.0f - d2 / 0.08f));
                const f32 ndl = std::max(0.0f, (-dx * 0.6f - dy * 0.5f) / 0.283f + nz * 0.6f);
                const f32 checker = ((static_cast<i32>(u * 24.0f) + static_cast<i32>(v * 24.0f)) & 1) ? 0.8f : 0.55f;
                r = 0.03f + 0.7f * ndl * checker;
                g = 0.03f + 0.5f * ndl * checker;
                b = 0.03f + 0.3f * ndl * checker;
                const f32 hx = u - 0.43f, hy = v - 0.46f;
                if (linear_hdr && hx * hx + hy * hy < 0.0012f) { r = 9.0f; g = 8.5f; b = 8.0f; } // specular hot spot
            }
            const usize i = (static_cast<usize>(y) * w + x) * 3;
            img.rgb[i] = r;
            img.rgb[i + 1] = g;
            img.rgb[i + 2] = b;
            if (!linear_hdr) {
                for (int c = 0; c < 3; ++c) img.rgb[i + c] = srgb_encode(img.rgb[i + c]);
            }
        }
    }
    return img;
}

ImageRGB add_noise(const ImageRGB& src, f32 sigma, u32 seed, bool clamp01) {
    ImageRGB out = src;
    std::mt19937 rng(seed);
    std::normal_distribution<f32> n(0.0f, sigma);
    for (f32& v : out.rgb) {
        v += n(rng);
        if (clamp01) v = std::clamp(v, 0.0f, 1.0f);
        else v = std::max(v, 0.0f);
    }
    return out;
}

f32 mean_of(const std::vector<f32>& e) {
    return error_stats(e).mean;
}

} // namespace

int main() {
    const u32 W = 192, H = 128;
    const ImageRGB ldr = make_scene(W, H, false);
    const ImageRGB hdr = make_scene(W, H, true);

    // 1) Identical images: zero error everywhere
    {
        const auto e = flip_ldr(ldr, ldr);
        const ErrorStats s = error_stats(e);
        std::printf("[1] identical LDR: mean %.6f max %.6f\n", s.mean, s.max);
        CHECK(e.size() == static_cast<usize>(W) * H, "wrong size %zu", e.size());
        CHECK(s.max == 0.0f, "identical images gave error %.6f", s.max);
        const ErrorStats sh = error_stats(flip_hdr(hdr, hdr));
        CHECK(sh.max == 0.0f, "identical HDR images gave error %.6f", sh.max);
    }

    // 2) Black vs white is (almost) maximal error
    {
        ImageRGB black{W, H, std::vector<f32>(static_cast<usize>(W) * H * 3, 0.0f)};
        ImageRGB white{W, H, std::vector<f32>(static_cast<usize>(W) * H * 3, 1.0f)};
        const ErrorStats s = error_stats(flip_ldr(black, white));
        std::printf("[2] black vs white: mean %.4f\n", s.mean);
        CHECK(s.mean > 0.9f, "black/white difference too small: %.4f", s.mean);
    }

    // 3) Monotonic: more noise -> more error; a 1% exposure change is nearly invisible
    {
        const f32 e1 = mean_of(flip_ldr(ldr, add_noise(ldr, 0.01f, 1, true)));
        const f32 e2 = mean_of(flip_ldr(ldr, add_noise(ldr, 0.04f, 1, true)));
        const f32 e3 = mean_of(flip_ldr(ldr, add_noise(ldr, 0.12f, 1, true)));
        ImageRGB shifted = ldr;
        for (f32& v : shifted.rgb) v = srgb_encode(srgb_decode(v) * 1.01f);
        const f32 es = mean_of(flip_ldr(ldr, shifted));
        std::printf("[3] noise 1%%/4%%/12%%: %.4f %.4f %.4f | +1%% exposure: %.4f\n", e1, e2, e3, es);
        CHECK(e1 < e2 && e2 < e3, "error not monotonic in noise (%.4f %.4f %.4f)", e1, e2, e3);
        CHECK(es < 0.03f, "1%% exposure change rated too visible: %.4f", es);
        CHECK(e3 > 0.15f, "12%% noise rated too invisible: %.4f", e3);
    }

    // 4) Bias: uniformly half as bright -> -1 EV everywhere, no tint
    {
        ImageRGB half = hdr;
        for (f32& v : half.rgb) v *= 0.5f;
        const BiasReport b = luminance_bias(hdr, half);
        std::printf("[4] half exposure: overall %.3f shadows %.3f mid %.3f high %.3f EV, rgb %.3f %.3f %.3f\n",
                    b.overall_ev, b.shadows_ev, b.midtones_ev, b.highlights_ev, b.rgb_ratio[0], b.rgb_ratio[1],
                    b.rgb_ratio[2]);
        CHECK(std::abs(b.overall_ev + 1.0f) < 0.01f, "overall %.3f", b.overall_ev);
        CHECK(std::abs(b.shadows_ev + 1.0f) < 0.01f && std::abs(b.highlights_ev + 1.0f) < 0.01f, "bands wrong");
        CHECK(std::abs(b.rgb_ratio[0] - 1.0f) < 1e-3f && std::abs(b.rgb_ratio[2] - 1.0f) < 1e-3f, "false tint");
    }

    // 5) Bias localises: only the shadows darker (an ambient / GI problem) -> shadows negative, highlights ~0
    {
        ImageRGB dark_shadows = hdr;
        for (usize i = 0; i < dark_shadows.rgb.size(); i += 3) {
            const f32 l = luminance(hdr.rgb[i], hdr.rgb[i + 1], hdr.rgb[i + 2]);
            if (l < 0.08f) {
                for (int c = 0; c < 3; ++c) dark_shadows.rgb[i + c] *= 0.5f;
            }
        }
        const BiasReport b = luminance_bias(hdr, dark_shadows, 4);
        std::printf("[5] dark shadows only: shadows %.3f mid %.3f high %.3f EV\n", b.shadows_ev, b.midtones_ev,
                    b.highlights_ev);
        CHECK(b.shadows_ev < -0.2f && b.shadows_ev < b.midtones_ev - 0.2f, "shadow darkening not localised: %.3f",
              b.shadows_ev);
        CHECK(std::abs(b.highlights_ev) < 0.05f, "highlights wrongly flagged: %.3f", b.highlights_ev);
    }

    // 6) Tint: +20% red at equal luminance shape -> red ratio > 1, blue < 1
    {
        ImageRGB warm = hdr;
        for (usize i = 0; i < warm.rgb.size(); i += 3) warm.rgb[i] *= 1.2f;
        const BiasReport b = luminance_bias(hdr, warm);
        std::printf("[6] warm tint: rgb ratio %.3f %.3f %.3f\n", b.rgb_ratio[0], b.rgb_ratio[1], b.rgb_ratio[2]);
        CHECK(b.rgb_ratio[0] > 1.1f && b.rgb_ratio[2] < 1.0f, "tint not detected");
    }

    // 7) HDR-FLIP sees highlight-only differences that a single mid exposure would clip away
    {
        ImageRGB hot = hdr;
        bool any = false;
        for (usize i = 0; i < hot.rgb.size(); i += 3) {
            if (luminance(hdr.rgb[i], hdr.rgb[i + 1], hdr.rgb[i + 2]) > 1.5f) {
                for (int c = 0; c < 3; ++c) hot.rgb[i + c] *= 0.5f;
                any = true;
            }
        }
        const f32 e_hdr = error_stats(flip_hdr(hdr, hot)).max;
        std::printf("[7] highlight-only change: HDR-FLIP max %.4f (hot pixels present: %d)\n", e_hdr, any ? 1 : 0);
        CHECK(any, "test scene has no highlights");
        CHECK(e_hdr > 0.2f, "HDR-FLIP missed the highlight change: %.4f", e_hdr);
    }

    // 8) Visualisations have the right size; speed at 720p
    {
        const auto e = flip_ldr(ldr, add_noise(ldr, 0.05f, 3, true));
        CHECK(error_heatmap(e, W, H).size() == static_cast<usize>(W) * H * 4, "heatmap size");
        CHECK(bias_map(hdr, hdr).size() == static_cast<usize>(W) * H * 4, "bias map size");
        const ImageRGB big = make_scene(1280, 720, true);
        const ImageRGB big_n = add_noise(big, 0.02f, 4, false);
        const auto t0 = std::chrono::steady_clock::now();
        const auto eb = flip_hdr(big, big_n);
        const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("[8] HDR-FLIP 1280x720, 4 exposures: %.0f ms (mean %.4f)\n", ms, error_stats(eb).mean);
    }

    std::printf("image_compare_tests: all passed\n");
    return 0;
}
