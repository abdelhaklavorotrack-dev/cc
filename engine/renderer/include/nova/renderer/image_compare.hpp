#pragma once

// NOVA image comparison: the "judge" of the reference loop.
//
//  * FLIP (Andersson et al. 2020, "FLIP: A Difference Evaluator for Alternating Images"): per-pixel perceptual
//    error in [0, 1] from a colour pipeline (contrast-sensitivity filtering in YCxCz, Hunt-adjusted HyAB distance)
//    and a feature pipeline (edge + point detectors on the achromatic channel). LDR version on display-encoded
//    images; HDR version = max of LDR-FLIP over several exposures of an ACES-tonemapped linear image.
//  * Luminance bias: where real-time is darker / brighter than the reference, split into shadows / midtones /
//    highlights, plus white-balance drift. This is what tells you WHICH term (ambient, sun, specular...) is off.
//
// Pure CPU, no GPU or engine dependencies, so it is unit-tested and usable from tools.

#include "nova/core/types.hpp"

#include <vector>

namespace nova::renderer::imgcmp {

// 3 floats per pixel, row-major. Linear radiance or display-encoded sRGB depending on the function.
struct ImageRGB {
    u32 width = 0;
    u32 height = 0;
    std::vector<f32> rgb;

    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0 && rgb.size() == static_cast<usize>(width) * height * 3u;
    }
};

struct FlipConfig {
    f32 pixels_per_degree = 67.0206f; // 0.7 m from a 24" 4K monitor (FLIP's default observer)
    u32 hdr_exposures = 4;            // HDR-FLIP: LDR-FLIP evaluated at this many exposures, per-pixel max
};

// LDR-FLIP of two display-encoded sRGB images with values in [0, 1]. Returns width*height errors in [0, 1].
[[nodiscard]] std::vector<f32> flip_ldr(const ImageRGB& reference_srgb, const ImageRGB& test_srgb,
                                        const FlipConfig& config = {});

// HDR-FLIP of two linear radiance images (same scale). Exposure range is derived from the reference.
[[nodiscard]] std::vector<f32> flip_hdr(const ImageRGB& reference_linear, const ImageRGB& test_linear,
                                        const FlipConfig& config = {});

struct ErrorStats {
    f32 mean = 0.0f;
    f32 median = 0.0f;
    f32 p95 = 0.0f;
    f32 p99 = 0.0f;
    f32 max = 0.0f;
};
[[nodiscard]] ErrorStats error_stats(const std::vector<f32>& errors);

struct BiasReport {
    f32 overall_ev = 0.0f;    // mean log2(test / reference) over blocks (negative = real-time darker)
    f32 shadows_ev = 0.0f;    // blocks below the reference's 25th luminance percentile
    f32 midtones_ev = 0.0f;
    f32 highlights_ev = 0.0f; // blocks above the reference's 90th percentile
    f32 rgb_ratio[3] = {1.0f, 1.0f, 1.0f}; // channel ratio test/ref divided by luminance ratio (1 = no tint)
    u32 blocks = 0;
};
// Compares block-averaged (block x block pixels, removes sampling noise) linear images.
[[nodiscard]] BiasReport luminance_bias(const ImageRGB& reference_linear, const ImageRGB& test_linear, u32 block = 8);

// Visualisations (RGBA8): FLIP error with the magma colour map; signed EV bias, blue = darker, red = brighter.
[[nodiscard]] std::vector<u8> error_heatmap(const std::vector<f32>& errors, u32 width, u32 height);
[[nodiscard]] std::vector<u8> bias_map(const ImageRGB& reference_linear, const ImageRGB& test_linear,
                                       f32 range_ev = 1.0f, u32 block = 4);

// Helpers.
[[nodiscard]] f32 luminance(f32 r, f32 g, f32 b) noexcept;
[[nodiscard]] f32 srgb_encode(f32 linear) noexcept;
[[nodiscard]] f32 srgb_decode(f32 encoded) noexcept;
// ACES filmic fit (Narkowicz) then sRGB encoding: linear radiance * 2^exposure -> display image in [0, 1].
[[nodiscard]] ImageRGB tonemap_aces_srgb(const ImageRGB& linear, f32 exposure_ev);

} // namespace nova::renderer::imgcmp
