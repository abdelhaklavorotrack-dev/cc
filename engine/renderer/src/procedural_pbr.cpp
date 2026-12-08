#include "nova/renderer/procedural_pbr.hpp"

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

namespace nova::renderer {

namespace {

using math::Vec2;
using math::Vec3;

[[nodiscard]] inline f32 fract_f(f32 x) noexcept {
    return x - std::floor(x);
}

[[nodiscard]] inline Vec2 fract2(Vec2 v) noexcept {
    return {fract_f(v.x), fract_f(v.y)};
}

[[nodiscard]] inline f32 mod_pos(f32 x, f32 m) noexcept {
    const f32 r = std::fmod(x, m);
    return (r < 0.0f) ? (r + m) : r;
}

[[nodiscard]] inline f32 clamp01(f32 x) noexcept {
    return std::clamp(x, 0.0f, 1.0f);
}

[[nodiscard]] inline f32 smoothstep_f(f32 e0, f32 e1, f32 x) noexcept {
    const f32 t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] inline f32 mix_f(f32 a, f32 b, f32 t) noexcept {
    return a + (b - a) * t;
}

[[nodiscard]] inline Vec3 mix3(Vec3 a, Vec3 b, f32 t) noexcept {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

[[nodiscard]] inline Vec3 mul3(Vec3 a, Vec3 b) noexcept {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

[[nodiscard]] inline f32 h21(Vec2 p, Vec2 seed) noexcept {
    p = {p.x + seed.x, p.y + seed.y};
    Vec3 p3{fract_f(p.x * 0.1031f), fract_f(p.y * 0.1031f), fract_f(p.x * 0.1031f)};
    const f32 d = p3.x * (p3.y + 33.33f) + p3.y * (p3.z + 33.33f) + p3.z * (p3.x + 33.33f);
    p3 = {p3.x + d, p3.y + d, p3.z + d};
    return fract_f((p3.x + p3.y) * p3.z);
}

// Periodic value noise wrapping at integer frequency `f` -> guaranteed 100% seamless tiling on [0, 1].
[[nodiscard]] inline f32 vnoise(Vec2 uv, Vec2 f, Vec2 seed) noexcept {
    const Vec2 p{uv.x * f.x, uv.y * f.y};
    const Vec2 i{std::floor(p.x), std::floor(p.y)};
    const Vec2 fr{p.x - i.x, p.y - i.y};
    const Vec2 u{
        fr.x * fr.x * fr.x * (fr.x * (fr.x * 6.0f - 15.0f) + 10.0f),
        fr.y * fr.y * fr.y * (fr.y * (fr.y * 6.0f - 15.0f) + 10.0f),
    };
    const Vec2 i0{mod_pos(i.x, f.x), mod_pos(i.y, f.y)};
    const Vec2 i1{mod_pos(i.x + 1.0f, f.x), mod_pos(i.y + 1.0f, f.y)};
    const f32 a = h21(i0, seed);
    const f32 b = h21({i1.x, i0.y}, seed);
    const f32 c = h21({i0.x, i1.y}, seed);
    const f32 d = h21(i1, seed);
    return mix_f(mix_f(a, b, u.x), mix_f(c, d, u.x), u.y);
}

[[nodiscard]] inline f32 vn(Vec2 uv, f32 f, Vec2 seed) noexcept {
    return vnoise(uv, {f, f}, seed);
}

[[nodiscard]] inline f32 fbm5(Vec2 uv, f32 f, Vec2 seed) noexcept {
    f32 s = 0.0f;
    f32 a = 0.5f;
    for (int i = 0; i < 5; ++i) {
        const f32 o = static_cast<f32>(i) * 0.173f;
        s += a * vn({uv.x + o, uv.y + o}, f, seed);
        f *= 2.0f;
        a *= 0.5f;
    }
    return s / 0.96875f;
}

[[nodiscard]] inline u8 linear_to_srgb_u8(f32 x) noexcept {
    const f32 c = clamp01(x);
    const f32 s = (c <= 0.0031308f) ? (c * 12.92f) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
    return static_cast<u8>(std::clamp(std::lround(s * 255.0f), 0l, 255l));
}

[[nodiscard]] inline u8 linear_u8(f32 x) noexcept {
    return static_cast<u8>(std::clamp(std::lround(clamp01(x) * 255.0f), 0l, 255l));
}

struct SurfaceSample {
    f32 h = 0.0f;
    Vec3 alb{0.0f, 0.0f, 0.0f};
    f32 ao = 1.0f;
    f32 rough = 0.5f;
};

[[nodiscard]] SurfaceSample eval_limestone(Vec2 uv_in, f32 u_tile, Vec2 u_seed) noexcept {
    constexpr f32 kR = 8.0f;
    constexpr f32 kC = 4.0f;

    const Vec2 uv = fract2(uv_in);
    SurfaceSample s;

    // Slab layout: running bond, per-row random offset, slightly wandering joints
    const Vec2 warp{
        (vn(uv, 6.0f, u_seed) - 0.5f) * 0.008f,
        (vn({uv.x + 0.41f, uv.y + 0.41f}, 6.0f, u_seed) - 0.5f) * 0.008f,
    };
    const Vec2 q = fract2({uv.x + warp.x, uv.y + warp.y});
    const f32 row = std::floor(q.y * kR);
    const f32 ry = fract_f(q.y * kR);
    const f32 off = h21({row, 3.7f}, u_seed);
    const f32 xs = fract_f(q.x - off);
    const f32 col = std::floor(xs * kC);
    const f32 rx = fract_f(xs * kC);
    const Vec2 id{row, col};

    const f32 r1 = h21({id.x + 11.1f, id.y + 5.3f}, u_seed);
    const f32 r2 = h21({id.x + 27.9f, id.y + 1.7f}, u_seed);
    const f32 r3 = h21({id.x + 51.3f, id.y + 9.1f}, u_seed);

    const Vec2 slab{u_tile / kC, u_tile / kR};
    const f32 dx = std::min(rx, 1.0f - rx) * slab.x;
    const f32 dy = std::min(ry, 1.0f - ry) * slab.y;
    const f32 ed = std::min(dx, dy);

    const f32 jw = 0.0035f + 0.0025f * vn(uv, 40.0f, u_seed);
    const f32 joint = 1.0f - smoothstep_f(jw, jw + 0.0025f, ed);
    const f32 bev_w = 0.018f + 0.03f * vn({uv.x + 0.6f, uv.y + 0.6f}, 70.0f, u_seed);
    const f32 roll = 1.0f - smoothstep_f(0.0f, bev_w, ed);

    // Height in metres
    f32 h = 0.0f;
    const Vec2 tilt{(r1 - 0.5f) * 0.010f, (r2 - 0.5f) * 0.010f};
    h += tilt.x * (rx - 0.5f) + tilt.y * (ry - 0.5f);
    h += (fbm5(uv, 3.0f, u_seed) - 0.5f) * 0.0018f;
    h += (fbm5({uv.x + 0.2f, uv.y + 0.2f}, 28.0f, u_seed) - 0.5f) * 0.0007f;
    h += (vn(uv, 360.0f, u_seed) - 0.5f) * 0.00022f +
         (vn({uv.x + 0.3f, uv.y + 0.3f}, 720.0f, u_seed) - 0.5f) * 0.0001f;

    const f32 pit = smoothstep_f(0.86f, 0.95f, vn({uv.x + 0.13f, uv.y + 0.13f}, 140.0f, u_seed)) *
                    smoothstep_f(0.35f, 0.65f, vn({uv.x + 0.51f, uv.y + 0.51f}, 330.0f, u_seed));
    const f32 bigp = smoothstep_f(0.90f, 0.97f, vn({uv.x + 0.77f, uv.y + 0.77f}, 52.0f, u_seed)) *
                     smoothstep_f(0.40f, 0.70f, vn({uv.x + 0.29f, uv.y + 0.29f}, 150.0f, u_seed));
    const f32 pits = clamp01(pit + bigp);
    const f32 crack = (1.0f - smoothstep_f(0.0f, 0.006f,
                                           std::abs(vn({uv.x + 0.17f, uv.y + 0.43f}, 7.0f, u_seed) - 0.5f))) *
                      smoothstep_f(0.55f, 0.80f, vn(uv, 5.0f, u_seed));

    h -= pit * 0.0014f + bigp * 0.0026f;
    h -= crack * 0.0005f;
    h -= roll * roll * 0.0030f + joint * 0.0040f;
    s.h = h;

    // Albedo (exact warm pale limestone shading)
    Vec3 alb{0.62f, 0.50f, 0.35f};
    alb = alb * mix_f(0.80f, 1.12f, r3);
    alb = mul3(alb, mix3({1.04f, 1.0f, 0.90f}, {0.96f, 0.99f, 1.04f}, r1));
    alb = alb * (0.82f + 0.36f * fbm5({uv.x + 0.05f, uv.y + 0.05f}, 5.0f, u_seed));
    alb = alb * (0.90f + 0.20f * fbm5({uv.x + 0.31f, uv.y + 0.31f}, 18.0f, u_seed));
    const f32 vein = smoothstep_f(0.52f, 0.72f,
                                  vnoise({uv.x + warp.x * 20.0f, uv.y + warp.y * 20.0f}, {4.0f, 60.0f}, u_seed));
    alb = mix3(alb, mul3(alb, {0.80f, 0.70f, 0.58f}), vein * 0.55f);
    alb = alb * (0.93f + 0.14f * vn(uv, 700.0f, u_seed));
    alb = mix3(alb, {0.10f, 0.065f, 0.04f}, pits * 0.88f);
    alb = alb * (1.0f - crack * 0.35f);
    const f32 dirt = clamp01(joint + (1.0f - smoothstep_f(jw, jw + 0.012f, ed)) * 0.5f);
    alb = mix3(alb, {0.055f, 0.04f, 0.028f}, dirt * 0.9f);
    alb = alb * (1.0f + roll * 0.05f);
    s.alb = {clamp01(alb.x), clamp01(alb.y), clamp01(alb.z)};

    // AO & Roughness
    s.ao = std::clamp(1.0f - joint * 0.92f - pits * 0.55f - roll * roll * 0.3f - crack * 0.3f, 0.05f, 1.0f);
    const f32 worn = smoothstep_f(0.30f, 0.75f, fbm5({uv.x + 0.6f, uv.y + 0.6f}, 9.0f, u_seed));
    f32 rough = mix_f(0.58f, 0.26f, worn) + (r2 - 0.5f) * 0.14f + (vn(uv, 500.0f, u_seed) - 0.5f) * 0.12f;
    rough = mix_f(rough, 0.92f, clamp01(pits + joint));
    rough += roll * 0.18f;
    s.rough = std::clamp(rough, 0.12f, 1.0f);
    return s;
}

} // namespace

ProceduralPbrMaps make_limestone_paver_maps(const LimestonePaverConfig& cfg) {
    const u32 res = std::clamp(cfg.resolution, 128u, 4096u);
    const f32 tile_m = std::max(cfg.tile_metres, 0.1f);
    const Vec2 u_seed{cfg.seed * 37.7f, cfg.seed * 11.3f};

    ProceduralPbrMaps out;
    const usize px_count = static_cast<usize>(res) * res;
    out.albedo = {res, res, std::vector<u8>(px_count * 4, 255u)};
    out.normal = {res, res, std::vector<u8>(px_count * 4, 255u)};
    out.metallic_roughness = {res, res, std::vector<u8>(px_count * 4, 255u)};
    out.occlusion = {res, res, std::vector<u8>(px_count * 4, 255u)};
    std::vector<f32> heights(px_count, 0.0f);

    const u32 hw_threads = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    const f32 inv_res = 1.0f / static_cast<f32>(res);

    // Pass 1: Evaluate height, albedo, AO & roughness in parallel (1 surf() eval per pixel!)
    {
        std::vector<std::thread> workers;
        workers.reserve(hw_threads);
        for (u32 ti = 0; ti < hw_threads; ++ti) {
            const u32 y0 = (res * ti) / hw_threads;
            const u32 y1 = (res * (ti + 1)) / hw_threads;
            workers.emplace_back([&, y0, y1]() {
                for (u32 y = y0; y < y1; ++y) {
                    const f32 v = (static_cast<f32>(y) + 0.5f) * inv_res;
                    for (u32 x = 0; x < res; ++x) {
                        const f32 u = (static_cast<f32>(x) + 0.5f) * inv_res;
                        const SurfaceSample s = eval_limestone({u, v}, tile_m, u_seed);
                        const usize idx = static_cast<usize>(y) * res + x;
                        heights[idx] = s.h;

                        const usize p4 = idx * 4;
                        // Encode linear limestone albedo to sRGB for VK_FORMAT_R8G8B8A8_SRGB
                        out.albedo.rgba[p4 + 0] = linear_to_srgb_u8(s.alb.x);
                        out.albedo.rgba[p4 + 1] = linear_to_srgb_u8(s.alb.y);
                        out.albedo.rgba[p4 + 2] = linear_to_srgb_u8(s.alb.z);
                        out.albedo.rgba[p4 + 3] = 255u;

                        const u8 ao_u8 = linear_u8(s.ao);
                        const u8 rough_u8 = linear_u8(s.rough);
                        // glTF ORM layout: R=AO, G=Roughness, B=Metallic (0)
                        out.metallic_roughness.rgba[p4 + 0] = ao_u8;
                        out.metallic_roughness.rgba[p4 + 1] = rough_u8;
                        out.metallic_roughness.rgba[p4 + 2] = 0u;
                        out.metallic_roughness.rgba[p4 + 3] = 255u;

                        out.occlusion.rgba[p4 + 0] = ao_u8;
                        out.occlusion.rgba[p4 + 1] = ao_u8;
                        out.occlusion.rgba[p4 + 2] = ao_u8;
                        out.occlusion.rgba[p4 + 3] = 255u;
                    }
                }
            });
        }
        for (auto& w : workers) w.join();
    }

    // Pass 2: Exact seamless periodic central-difference tangent-space normal map
    {
        const f32 inv_2e_tile = 1.0f / (2.0f * inv_res * tile_m);
        std::vector<std::thread> workers;
        workers.reserve(hw_threads);
        for (u32 ti = 0; ti < hw_threads; ++ti) {
            const u32 y0 = (res * ti) / hw_threads;
            const u32 y1 = (res * (ti + 1)) / hw_threads;
            workers.emplace_back([&, y0, y1]() {
                for (u32 y = y0; y < y1; ++y) {
                    const u32 ym = (y == 0) ? (res - 1) : (y - 1);
                    const u32 yp = (y + 1 == res) ? 0 : (y + 1);
                    for (u32 x = 0; x < res; ++x) {
                        const u32 xm = (x == 0) ? (res - 1) : (x - 1);
                        const u32 xp = (x + 1 == res) ? 0 : (x + 1);
                        const f32 hx = heights[static_cast<usize>(y) * res + xp] -
                                       heights[static_cast<usize>(y) * res + xm];
                        const f32 hy = heights[static_cast<usize>(yp) * res + x] -
                                       heights[static_cast<usize>(ym) * res + x];
                        const f32 gx = hx * inv_2e_tile;
                        const f32 gy = hy * inv_2e_tile;
                        const f32 inv_len = 1.0f / std::sqrt(gx * gx + gy * gy + 1.0f);
                        const f32 nx = (-gx * inv_len) * 0.5f + 0.5f;
                        const f32 ny = (-gy * inv_len) * 0.5f + 0.5f;
                        const f32 nz = (1.0f * inv_len) * 0.5f + 0.5f;
                        const usize p4 = (static_cast<usize>(y) * res + x) * 4;
                        out.normal.rgba[p4 + 0] = linear_u8(nx);
                        out.normal.rgba[p4 + 1] = linear_u8(ny);
                        out.normal.rgba[p4 + 2] = linear_u8(nz);
                        out.normal.rgba[p4 + 3] = 255u;
                    }
                }
            });
        }
        for (auto& w : workers) w.join();
    }

    return out;
}

} // namespace nova::renderer
