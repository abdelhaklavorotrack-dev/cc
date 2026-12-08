#include "nova/renderer/image_compare.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace nova::renderer::imgcmp {
namespace {

constexpr f32 kPi = 3.14159265358979f;
// D65 white of the linear sRGB -> XYZ matrix below (row sums).
constexpr f32 kWhiteX = 0.950428545f;
constexpr f32 kWhiteY = 1.0f;
constexpr f32 kWhiteZ = 1.088900371f;

struct V3 {
    f32 x, y, z;
};

V3 rgb_to_xyz(V3 c) noexcept {
    return {0.4124564f * c.x + 0.3575761f * c.y + 0.1804375f * c.z,
            0.2126729f * c.x + 0.7151522f * c.y + 0.0721750f * c.z,
            0.0193339f * c.x + 0.1191920f * c.y + 0.9503041f * c.z};
}

V3 xyz_to_rgb(V3 c) noexcept {
    return {3.2404542f * c.x - 1.5371385f * c.y - 0.4985314f * c.z,
            -0.9692660f * c.x + 1.8760108f * c.y + 0.0415560f * c.z,
            0.0556434f * c.x - 0.2040259f * c.y + 1.0572252f * c.z};
}

// FLIP's opponent space (linearised CIELab): Y' = 116 Yn - 16, Cx = 500 (Xn - Yn), Cz = 200 (Yn - Zn).
V3 xyz_to_ycxcz(V3 c) noexcept {
    const f32 xn = c.x / kWhiteX, yn = c.y / kWhiteY, zn = c.z / kWhiteZ;
    return {116.0f * yn - 16.0f, 500.0f * (xn - yn), 200.0f * (yn - zn)};
}

V3 ycxcz_to_xyz(V3 c) noexcept {
    const f32 yn = (c.x + 16.0f) / 116.0f;
    const f32 xn = c.y / 500.0f + yn;
    const f32 zn = yn - c.z / 200.0f;
    return {xn * kWhiteX, yn * kWhiteY, zn * kWhiteZ};
}

f32 lab_f(f32 t) noexcept {
    constexpr f32 d = 6.0f / 29.0f;
    return t > d * d * d ? std::cbrt(t) : t / (3.0f * d * d) + 4.0f / 29.0f;
}

V3 xyz_to_lab(V3 c) noexcept {
    const f32 fx = lab_f(c.x / kWhiteX), fy = lab_f(c.y / kWhiteY), fz = lab_f(c.z / kWhiteZ);
    return {116.0f * fy - 16.0f, 500.0f * (fx - fy), 200.0f * (fy - fz)};
}

// Hunt effect: chroma perceived lower at low luminance.
V3 hunt(V3 lab) noexcept {
    return {lab.x, 0.01f * lab.x * lab.y, 0.01f * lab.x * lab.z};
}

f32 hyab(V3 a, V3 b) noexcept {
    const f32 da = a.y - b.y, db = a.z - b.z;
    return std::abs(a.x - b.x) + std::sqrt(da * da + db * db);
}

V3 clamp01(V3 c) noexcept {
    return {std::clamp(c.x, 0.0f, 1.0f), std::clamp(c.y, 0.0f, 1.0f), std::clamp(c.z, 0.0f, 1.0f)};
}

// Clamp-to-edge separable convolution of a single-channel image.
void convolve_sep(const std::vector<f32>& src, std::vector<f32>& dst, std::vector<f32>& tmp, u32 w, u32 h,
                  const std::vector<f32>& kx, const std::vector<f32>& ky) {
    const i32 rx = static_cast<i32>(kx.size() / 2);
    const i32 ry = static_cast<i32>(ky.size() / 2);
    tmp.resize(src.size());
    dst.resize(src.size());
    for (u32 y = 0; y < h; ++y) {
        const f32* row = src.data() + static_cast<usize>(y) * w;
        f32* out = tmp.data() + static_cast<usize>(y) * w;
        for (u32 x = 0; x < w; ++x) {
            f32 acc = 0.0f;
            for (i32 k = -rx; k <= rx; ++k) {
                const i32 sx = std::clamp(static_cast<i32>(x) + k, 0, static_cast<i32>(w) - 1);
                acc += row[sx] * kx[static_cast<usize>(k + rx)];
            }
            out[x] = acc;
        }
    }
    for (u32 y = 0; y < h; ++y) {
        f32* out = dst.data() + static_cast<usize>(y) * w;
        for (u32 x = 0; x < w; ++x) {
            f32 acc = 0.0f;
            for (i32 k = -ry; k <= ry; ++k) {
                const i32 sy = std::clamp(static_cast<i32>(y) + k, 0, static_cast<i32>(h) - 1);
                acc += tmp[static_cast<usize>(sy) * w + x] * ky[static_cast<usize>(k + ry)];
            }
            out[x] = acc;
        }
    }
}

// exp(-pi^2 x^2 / b) sampled at x = i / ppd degrees, radius r.
std::vector<f32> csf_gauss_1d(f32 b, f32 ppd, i32 r) {
    std::vector<f32> k(static_cast<usize>(2 * r + 1));
    for (i32 i = -r; i <= r; ++i) {
        const f32 x = static_cast<f32>(i) / ppd;
        k[static_cast<usize>(i + r)] = std::exp(-kPi * kPi * x * x / b);
    }
    return k;
}

f32 sum(const std::vector<f32>& v) {
    return std::accumulate(v.begin(), v.end(), 0.0f);
}

void normalize_sum(std::vector<f32>& v) {
    const f32 s = sum(v);
    if (s > 0.0f) {
        for (f32& x : v) x /= s;
    }
}

// Positive entries sum to 1, negative entries to -1 (FLIP's feature-filter normalisation).
void normalize_signed(std::vector<f32>& v) {
    f32 pos = 0.0f, neg = 0.0f;
    for (f32 x : v) {
        if (x > 0.0f) pos += x;
        else neg -= x;
    }
    for (f32& x : v) {
        if (x > 0.0f && pos > 0.0f) x /= pos;
        else if (x < 0.0f && neg > 0.0f) x /= neg;
    }
}

// Contrast-sensitivity filter of one YCxCz channel: sum of up to two Gaussians (a, b) in degrees.
void csf_filter(const std::vector<f32>& src, std::vector<f32>& dst, u32 w, u32 h, f32 ppd, f32 a1, f32 b1, f32 a2,
                f32 b2) {
    const f32 bmax = a2 > 0.0f ? std::max(b1, b2) : b1;
    const i32 r = std::max(1, static_cast<i32>(std::ceil(3.0f * std::sqrt(bmax / (2.0f * kPi * kPi)) * ppd)));
    std::vector<f32> tmp;
    std::vector<f32> g1 = csf_gauss_1d(b1, ppd, r);
    const f32 s1 = sum(g1);
    const f32 w1 = a1 * std::sqrt(kPi / b1) * s1 * s1; // 2-D sum of this component
    normalize_sum(g1);
    convolve_sep(src, dst, tmp, w, h, g1, g1);
    if (a2 <= 0.0f) return;
    std::vector<f32> g2 = csf_gauss_1d(b2, ppd, r);
    const f32 s2 = sum(g2);
    const f32 w2 = a2 * std::sqrt(kPi / b2) * s2 * s2;
    normalize_sum(g2);
    std::vector<f32> second;
    convolve_sep(src, second, tmp, w, h, g2, g2);
    const f32 inv = 1.0f / (w1 + w2);
    for (usize i = 0; i < dst.size(); ++i) dst[i] = (w1 * dst[i] + w2 * second[i]) * inv;
}

struct FeatureKernels {
    std::vector<f32> gauss;  // normalised Gaussian (orthogonal axis)
    std::vector<f32> edge;   // first derivative, signed-normalised
    std::vector<f32> point;  // second derivative, signed-normalised
};

FeatureKernels feature_kernels(f32 ppd) {
    const f32 sd = 0.5f * 0.082f * ppd;
    const i32 r = std::max(1, static_cast<i32>(std::ceil(3.0f * sd)));
    FeatureKernels k;
    for (i32 i = -r; i <= r; ++i) {
        const f32 x = static_cast<f32>(i);
        const f32 g = std::exp(-(x * x) / (2.0f * sd * sd));
        k.gauss.push_back(g);
        k.edge.push_back(-x * g);
        k.point.push_back((x * x / (sd * sd) - 1.0f) * g);
    }
    normalize_sum(k.gauss);
    normalize_signed(k.edge);
    normalize_signed(k.point);
    return k;
}

// Edge and point magnitudes of an achromatic image.
void feature_maps(const std::vector<f32>& y, u32 w, u32 h, const FeatureKernels& k, std::vector<f32>& edges,
                  std::vector<f32>& points) {
    std::vector<f32> tmp, gx, gy;
    convolve_sep(y, gx, tmp, w, h, k.edge, k.gauss);
    convolve_sep(y, gy, tmp, w, h, k.gauss, k.edge);
    edges.resize(y.size());
    for (usize i = 0; i < y.size(); ++i) edges[i] = std::sqrt(gx[i] * gx[i] + gy[i] * gy[i]);
    convolve_sep(y, gx, tmp, w, h, k.point, k.gauss);
    convolve_sep(y, gy, tmp, w, h, k.gauss, k.point);
    points.resize(y.size());
    for (usize i = 0; i < y.size(); ++i) points[i] = std::sqrt(gx[i] * gx[i] + gy[i] * gy[i]);
}

struct Prepared {
    std::vector<V3> hunt_lab; // CSF-filtered, Hunt-adjusted CIELab
    std::vector<f32> edges, points;
};

Prepared prepare(const ImageRGB& srgb, f32 ppd, const FeatureKernels& fk) {
    const u32 w = srgb.width, h = srgb.height;
    const usize n = static_cast<usize>(w) * h;
    std::array<std::vector<f32>, 3> ch;
    for (auto& c : ch) c.resize(n);
    std::vector<f32> achromatic(n);
    for (usize i = 0; i < n; ++i) {
        const V3 lin{srgb_decode(std::clamp(srgb.rgb[i * 3 + 0], 0.0f, 1.0f)),
                     srgb_decode(std::clamp(srgb.rgb[i * 3 + 1], 0.0f, 1.0f)),
                     srgb_decode(std::clamp(srgb.rgb[i * 3 + 2], 0.0f, 1.0f))};
        const V3 o = xyz_to_ycxcz(rgb_to_xyz(lin));
        ch[0][i] = o.x;
        ch[1][i] = o.y;
        ch[2][i] = o.z;
        achromatic[i] = (o.x + 16.0f) / 116.0f;
    }
    std::array<std::vector<f32>, 3> f;
    csf_filter(ch[0], f[0], w, h, ppd, 1.0f, 0.0047f, 0.0f, 1e-5f);    // achromatic
    csf_filter(ch[1], f[1], w, h, ppd, 1.0f, 0.0053f, 0.0f, 1e-5f);    // red-green
    csf_filter(ch[2], f[2], w, h, ppd, 34.1f, 0.04f, 13.5f, 0.025f);   // blue-yellow
    Prepared p;
    p.hunt_lab.resize(n);
    for (usize i = 0; i < n; ++i) {
        const V3 rgb = clamp01(xyz_to_rgb(ycxcz_to_xyz({f[0][i], f[1][i], f[2][i]})));
        p.hunt_lab[i] = hunt(xyz_to_lab(rgb_to_xyz(rgb)));
    }
    feature_maps(achromatic, w, h, fk, p.edges, p.points);
    return p;
}

f32 percentile(std::vector<f32> v, f32 q) {
    if (v.empty()) return 0.0f;
    const usize k = std::min(v.size() - 1, static_cast<usize>(q * static_cast<f32>(v.size() - 1) + 0.5f));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

std::vector<f32> block_luma(const ImageRGB& img, u32 block, u32& bw, u32& bh, std::vector<V3>* rgb_out) {
    bw = std::max(1u, img.width / block);
    bh = std::max(1u, img.height / block);
    std::vector<f32> out(static_cast<usize>(bw) * bh, 0.0f);
    if (rgb_out) rgb_out->assign(out.size(), V3{0.0f, 0.0f, 0.0f});
    for (u32 by = 0; by < bh; ++by) {
        for (u32 bx = 0; bx < bw; ++bx) {
            f64 r = 0.0, g = 0.0, b = 0.0;
            u32 cnt = 0;
            for (u32 y = by * block; y < std::min(img.height, (by + 1) * block); ++y) {
                for (u32 x = bx * block; x < std::min(img.width, (bx + 1) * block); ++x) {
                    const usize i = (static_cast<usize>(y) * img.width + x) * 3u;
                    r += std::max(0.0f, img.rgb[i]);
                    g += std::max(0.0f, img.rgb[i + 1]);
                    b += std::max(0.0f, img.rgb[i + 2]);
                    ++cnt;
                }
            }
            const f32 inv = cnt > 0 ? 1.0f / static_cast<f32>(cnt) : 0.0f;
            const V3 m{static_cast<f32>(r) * inv, static_cast<f32>(g) * inv, static_cast<f32>(b) * inv};
            const usize bi = static_cast<usize>(by) * bw + bx;
            out[bi] = luminance(m.x, m.y, m.z);
            if (rgb_out) (*rgb_out)[bi] = m;
        }
    }
    return out;
}

} // namespace

f32 luminance(f32 r, f32 g, f32 b) noexcept {
    return 0.2126729f * r + 0.7151522f * g + 0.0721750f * b;
}

f32 srgb_encode(f32 c) noexcept {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

f32 srgb_decode(f32 c) noexcept {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

ImageRGB tonemap_aces_srgb(const ImageRGB& linear, f32 exposure_ev) {
    ImageRGB out{linear.width, linear.height, std::vector<f32>(linear.rgb.size())};
    const f32 scale = std::exp2(exposure_ev);
    for (usize i = 0; i < linear.rgb.size(); ++i) {
        const f32 x = std::max(0.0f, linear.rgb[i]) * scale;
        const f32 t = std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
        out.rgb[i] = srgb_encode(t);
    }
    return out;
}

std::vector<f32> flip_ldr(const ImageRGB& ref, const ImageRGB& test, const FlipConfig& config) {
    if (!ref.valid() || !test.valid() || ref.width != test.width || ref.height != test.height) return {};
    const f32 ppd = std::max(config.pixels_per_degree, 1.0f);
    const FeatureKernels fk = feature_kernels(ppd);
    const Prepared a = prepare(ref, ppd, fk);
    const Prepared b = prepare(test, ppd, fk);

    constexpr f32 qc = 0.7f, qf = 0.5f, pc = 0.4f, pt = 0.95f;
    const V3 green = hunt(xyz_to_lab(rgb_to_xyz({0.0f, 1.0f, 0.0f})));
    const V3 blue = hunt(xyz_to_lab(rgb_to_xyz({0.0f, 0.0f, 1.0f})));
    const f32 cmax = std::pow(hyab(green, blue), qc);

    const usize n = a.hunt_lab.size();
    std::vector<f32> err(n);
    for (usize i = 0; i < n; ++i) {
        const f32 d = std::pow(hyab(a.hunt_lab[i], b.hunt_lab[i]), qc);
        const f32 ec = d < pc * cmax ? (pt / (pc * cmax)) * d : pt + ((d - pc * cmax) / (cmax - pc * cmax)) * (1.0f - pt);
        const f32 de = std::abs(a.edges[i] - b.edges[i]);
        const f32 dp = std::abs(a.points[i] - b.points[i]);
        const f32 ef = std::pow(std::max(de, dp) / std::sqrt(2.0f), qf);
        err[i] = std::clamp(std::pow(std::clamp(ec, 0.0f, 1.0f), 1.0f - std::clamp(ef, 0.0f, 1.0f)), 0.0f, 1.0f);
    }
    return err;
}

std::vector<f32> flip_hdr(const ImageRGB& ref, const ImageRGB& test, const FlipConfig& config) {
    if (!ref.valid() || !test.valid() || ref.width != test.width || ref.height != test.height) return {};
    const usize n = static_cast<usize>(ref.width) * ref.height;
    std::vector<f32> lum(n);
    for (usize i = 0; i < n; ++i) lum[i] = luminance(ref.rgb[i * 3], ref.rgb[i * 3 + 1], ref.rgb[i * 3 + 2]);
    const f32 median = std::max(percentile(lum, 0.5f), 1e-6f);
    const f32 high = std::max(percentile(lum, 0.9995f), median); // robust "max": ignores a few fireflies
    // Darkest exposure puts the brightest 0.05% just below white; brightest lifts the median two stops above the
    // usual 18% key so the shadows get judged too.
    f32 e_lo = std::log2(0.85f / high);
    f32 e_hi = std::log2(0.18f / median) + 2.0f;
    if (e_lo > e_hi) std::swap(e_lo, e_hi);
    const u32 count = std::clamp(config.hdr_exposures, 1u, 9u);
    std::vector<f32> worst(n, 0.0f);
    for (u32 k = 0; k < count; ++k) {
        const f32 t = count > 1 ? static_cast<f32>(k) / static_cast<f32>(count - 1) : 0.5f;
        const f32 ev = e_lo + (e_hi - e_lo) * t;
        const std::vector<f32> e = flip_ldr(tonemap_aces_srgb(ref, ev), tonemap_aces_srgb(test, ev), config);
        for (usize i = 0; i < n; ++i) worst[i] = std::max(worst[i], e[i]);
    }
    return worst;
}

ErrorStats error_stats(const std::vector<f32>& errors) {
    ErrorStats s;
    if (errors.empty()) return s;
    f64 acc = 0.0;
    for (f32 e : errors) acc += e;
    s.mean = static_cast<f32>(acc / static_cast<f64>(errors.size()));
    s.median = percentile(errors, 0.5f);
    s.p95 = percentile(errors, 0.95f);
    s.p99 = percentile(errors, 0.99f);
    s.max = *std::max_element(errors.begin(), errors.end());
    return s;
}

BiasReport luminance_bias(const ImageRGB& ref, const ImageRGB& test, u32 block) {
    BiasReport r;
    if (!ref.valid() || !test.valid() || ref.width != test.width || ref.height != test.height) return r;
    block = std::max(1u, block);
    u32 bw = 0, bh = 0;
    std::vector<V3> rr, tr;
    const std::vector<f32> lr = block_luma(ref, block, bw, bh, &rr);
    const std::vector<f32> lt = block_luma(test, block, bw, bh, &tr);
    f64 mean_r = 0.0;
    for (f32 v : lr) mean_r += v;
    mean_r /= static_cast<f64>(std::max<usize>(1, lr.size()));
    const f32 eps = static_cast<f32>(mean_r) * 1e-3f + 1e-8f;
    const f32 p25 = percentile(lr, 0.25f);
    const f32 p90 = percentile(lr, 0.90f);
    f64 s_all = 0.0, s_sh = 0.0, s_mid = 0.0, s_hi = 0.0;
    u32 n_all = 0, n_sh = 0, n_mid = 0, n_hi = 0;
    f64 cr[3] = {0, 0, 0}, ct[3] = {0, 0, 0}, sum_lr = 0.0, sum_lt = 0.0;
    for (usize i = 0; i < lr.size(); ++i) {
        if (lr[i] < eps && lt[i] < eps) continue;
        const f64 d = std::log2((static_cast<f64>(lt[i]) + eps) / (static_cast<f64>(lr[i]) + eps));
        s_all += d;
        ++n_all;
        if (lr[i] < p25) { s_sh += d; ++n_sh; }
        else if (lr[i] > p90) { s_hi += d; ++n_hi; }
        else { s_mid += d; ++n_mid; }
        cr[0] += rr[i].x; cr[1] += rr[i].y; cr[2] += rr[i].z;
        ct[0] += tr[i].x; ct[1] += tr[i].y; ct[2] += tr[i].z;
        sum_lr += lr[i];
        sum_lt += lt[i];
    }
    auto avg = [](f64 s, u32 c) { return c > 0 ? static_cast<f32>(s / c) : 0.0f; };
    r.overall_ev = avg(s_all, n_all);
    r.shadows_ev = avg(s_sh, n_sh);
    r.midtones_ev = avg(s_mid, n_mid);
    r.highlights_ev = avg(s_hi, n_hi);
    r.blocks = n_all;
    const f64 lum_ratio = sum_lr > 0.0 ? sum_lt / sum_lr : 1.0;
    for (int c = 0; c < 3; ++c) {
        r.rgb_ratio[c] = (cr[c] > 0.0 && lum_ratio > 0.0) ? static_cast<f32>((ct[c] / cr[c]) / lum_ratio) : 1.0f;
    }
    return r;
}

std::vector<u8> error_heatmap(const std::vector<f32>& errors, u32 width, u32 height) {
    static constexpr f32 kMagma[9][3] = {{0, 0, 4},       {28, 16, 68},    {79, 18, 123},
                                         {129, 37, 129},  {181, 54, 122},  {229, 80, 100},
                                         {251, 135, 97},  {254, 194, 135}, {252, 253, 191}};
    std::vector<u8> out(static_cast<usize>(width) * height * 4u, 255u);
    for (usize i = 0; i < errors.size() && i < static_cast<usize>(width) * height; ++i) {
        const f32 t = std::clamp(errors[i], 0.0f, 1.0f) * 8.0f;
        const i32 k = std::min(7, static_cast<i32>(t));
        const f32 f = t - static_cast<f32>(k);
        for (int c = 0; c < 3; ++c) {
            out[i * 4 + static_cast<usize>(c)] =
                static_cast<u8>(std::lround(kMagma[k][c] + (kMagma[k + 1][c] - kMagma[k][c]) * f));
        }
    }
    return out;
}

std::vector<u8> bias_map(const ImageRGB& ref, const ImageRGB& test, f32 range_ev, u32 block) {
    if (!ref.valid() || !test.valid() || ref.width != test.width || ref.height != test.height) return {};
    block = std::max(1u, block);
    u32 bw = 0, bh = 0;
    const std::vector<f32> lr = block_luma(ref, block, bw, bh, nullptr);
    const std::vector<f32> lt = block_luma(test, block, bw, bh, nullptr);
    f64 mean_r = 0.0;
    for (f32 v : lr) mean_r += v;
    mean_r /= static_cast<f64>(std::max<usize>(1, lr.size()));
    const f32 eps = static_cast<f32>(mean_r) * 1e-3f + 1e-8f;
    const f32 key = 0.18f / std::max(static_cast<f32>(mean_r), 1e-6f);
    std::vector<u8> out(static_cast<usize>(ref.width) * ref.height * 4u, 255u);
    for (u32 y = 0; y < ref.height; ++y) {
        for (u32 x = 0; x < ref.width; ++x) {
            const usize bi = static_cast<usize>(std::min(y / block, bh - 1)) * bw + std::min(x / block, bw - 1);
            const f32 d = std::log2((lt[bi] + eps) / (lr[bi] + eps));
            const f32 t = std::clamp(d / std::max(range_ev, 1e-3f), -1.0f, 1.0f);
            const usize pi = static_cast<usize>(y) * ref.width + x;
            const f32 lref = luminance(ref.rgb[pi * 3], ref.rgb[pi * 3 + 1], ref.rgb[pi * 3 + 2]) * key;
            const f32 base = 0.15f + 0.45f * srgb_encode(lref / (1.0f + lref)); // faint image structure
            f32 r = base, g = base, b = base;
            if (t < 0.0f) { // darker than the reference -> blue
                r = base * (1.0f + t);
                g = base * (1.0f + t * 0.6f);
                b = base + (1.0f - base) * (-t);
            } else {        // brighter -> red
                r = base + (1.0f - base) * t;
                g = base * (1.0f - t * 0.6f);
                b = base * (1.0f - t);
            }
            out[pi * 4 + 0] = static_cast<u8>(std::lround(std::clamp(r, 0.0f, 1.0f) * 255.0f));
            out[pi * 4 + 1] = static_cast<u8>(std::lround(std::clamp(g, 0.0f, 1.0f) * 255.0f));
            out[pi * 4 + 2] = static_cast<u8>(std::lround(std::clamp(b, 0.0f, 1.0f) * 255.0f));
        }
    }
    return out;
}

} // namespace nova::renderer::imgcmp
