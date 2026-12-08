#pragma once

// NOVA PRISM Studio — 4K High-Detail Shader & Lighting Benchmark Pavilion
// Multi-core procedural 4K-grade PBR texture baker (Basalt-Travertine Tiles, Brushed CNC Iron,
// Hammered Gold/Copper, Fluted Architectural Concrete) + High-Subdivision Showcase Meshes.

#include "nova/math/math.hpp"
#include "nova/renderer/mesh.hpp"
#include "nova/renderer/world_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

namespace nova::benchmark {

using math::Vec2;
using math::Vec3;
using math::Vec4;
using renderer::ImageData;
using renderer::MeshData;
using renderer::Vertex;

struct PbrTextureSet {
    ImageData albedo;
    ImageData normal;
    ImageData mr; // G = roughness, B = metallic
    ImageData ao; // R = AO, G = height (for Steep POM!)
};

namespace detail {

inline u32 hash_u32(u32 x) noexcept {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

inline f32 hash2(int x, int y, u32 seed) noexcept {
    const u32 h = hash_u32(static_cast<u32>(x) * 374761393u + static_cast<u32>(y) * 668265263u + seed * 1442695041u);
    return static_cast<f32>(h & 0x00FFFFFFu) / static_cast<f32>(0x01000000u);
}

inline f32 vnoise_tile(f32 u, f32 v, int period, u32 seed) noexcept {
    const f32 fx = u * static_cast<f32>(period);
    const f32 fy = v * static_cast<f32>(period);
    const int x0 = static_cast<int>(std::floor(fx));
    const int y0 = static_cast<int>(std::floor(fy));
    const f32 tx = fx - static_cast<f32>(x0);
    const f32 ty = fy - static_cast<f32>(y0);
    const f32 sx = tx * tx * (3.0f - 2.0f * tx);
    const f32 sy = ty * ty * (3.0f - 2.0f * ty);
    auto wrap = [&](int a) noexcept {
        int r = a % period;
        return r < 0 ? r + period : r;
    };
    const int ix0 = wrap(x0), ix1 = wrap(x0 + 1);
    const int iy0 = wrap(y0), iy1 = wrap(y0 + 1);
    const f32 n00 = hash2(ix0, iy0, seed);
    const f32 n10 = hash2(ix1, iy0, seed);
    const f32 n01 = hash2(ix0, iy1, seed);
    const f32 n11 = hash2(ix1, iy1, seed);
    return math::lerp(math::lerp(n00, n10, sx), math::lerp(n01, n11, sx), sy);
}

inline f32 fbm_tile(f32 u, f32 v, int base_period, int octaves, u32 seed) noexcept {
    f32 sum = 0.0f, amp = 0.5f, norm = 0.0f;
    int p = base_period;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * vnoise_tile(u, v, p, seed + static_cast<u32>(i) * 97u);
        norm += amp;
        amp *= 0.5f;
        p *= 2;
    }
    return sum / std::max(norm, 1e-5f);
}

inline u8 to_u8(f32 v) noexcept {
    return static_cast<u8>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
}

template <typename Fn>
inline void parallel_rows(u32 height, Fn&& fn) {
    const u32 threads = std::min<u32>(std::max<u32>(2u, std::thread::hardware_concurrency()), 12u);
    std::vector<std::thread> pool;
    pool.reserve(threads);
    const u32 chunk = (height + threads - 1u) / threads;
    for (u32 t = 0; t < threads; ++t) {
        const u32 y0 = t * chunk;
        const u32 y1 = std::min(height, y0 + chunk);
        if (y0 >= y1) break;
        pool.emplace_back([&, y0, y1]() { fn(y0, y1); });
    }
    for (auto& th : pool) th.join();
}

inline void bake_normals_from_height(const std::vector<f32>& hmap, u32 res, f32 strength, ImageData& out_normal) {
    out_normal.width = res;
    out_normal.height = res;
    out_normal.rgba.resize(static_cast<usize>(res) * res * 4u);
    parallel_rows(res, [&](u32 y0, u32 y1) {
        const u32 mask = res - 1u;
        for (u32 y = y0; y < y1; ++y) {
            const u32 ym = (y - 1u) & mask;
            const u32 yp = (y + 1u) & mask;
            for (u32 x = 0; x < res; ++x) {
                const u32 xm = (x - 1u) & mask;
                const u32 xp = (x + 1u) & mask;
                const f32 hl = hmap[static_cast<usize>(y) * res + xm];
                const f32 hr = hmap[static_cast<usize>(y) * res + xp];
                const f32 hd = hmap[static_cast<usize>(ym) * res + x];
                const f32 hu = hmap[static_cast<usize>(yp) * res + x];
                const Vec3 n = math::normalize(Vec3{(hl - hr) * strength, (hd - hu) * strength, 1.0f});
                const usize idx = (static_cast<usize>(y) * res + x) * 4u;
                out_normal.rgba[idx + 0] = to_u8(n.x * 0.5f + 0.5f);
                out_normal.rgba[idx + 1] = to_u8(n.y * 0.5f + 0.5f);
                out_normal.rgba[idx + 2] = to_u8(n.z * 0.5f + 0.5f);
                out_normal.rgba[idx + 3] = 255u;
            }
        }
    });
}

} // namespace detail

// 1. 4K Architectural Travertine-Basalt Paver Floor (seamless stone slabs, micro-pores, chamfered joints, Steep POM height)
inline PbrTextureSet bake_4k_gallery_stone(u32 res = 2048u) {
    PbrTextureSet out;
    out.albedo = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    out.mr     = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    out.ao     = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    std::vector<f32> hmap(static_cast<usize>(res) * res, 0.5f);

    detail::parallel_rows(res, [&](u32 y0, u32 y1) {
        const f32 inv = 1.0f / static_cast<f32>(res);
        for (u32 y = y0; y < y1; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) * inv;
            for (u32 x = 0; x < res; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) * inv;

                // 4x4 architectural large-format stone slabs with running-bond offset
                const int row = static_cast<int>(std::floor(v * 4.0f));
                const f32 u_shift = std::fmod(u * 4.0f + (row & 1 ? 0.5f : 0.0f), 4.0f);
                const int col = static_cast<int>(std::floor(u_shift));
                const f32 fu = u_shift - std::floor(u_shift);
                const f32 fv = v * 4.0f - std::floor(v * 4.0f);

                const f32 edge_u = std::min(fu, 1.0f - fu);
                const f32 edge_v = std::min(fv, 1.0f - fv);
                const f32 edge = std::min(edge_u, edge_v);
                // Crisp 4mm architectural grout joint + subtle beveled stone chamfer
                const f32 joint = std::clamp((edge - 0.008f) / 0.014f, 0.0f, 1.0f);
                const f32 bevel = joint * joint * (3.0f - 2.0f * joint);

                const f32 tile_var = detail::hash2(col, row, 71u);
                const f32 vein_warp = detail::fbm_tile(u, v, 8, 4, 13u);
                const f32 vein = 0.5f + 0.5f * std::sin((u * 12.0f + v * 6.0f + vein_warp * 3.2f) * math::kPi);
                const f32 fine_grain = detail::fbm_tile(u, v, 32, 4, 29u);
                const f32 micro_pit = detail::vnoise_tile(u, v, 128, 53u);
                const f32 pit_dip = micro_pit < 0.14f ? (0.14f - micro_pit) * 1.6f : 0.0f;

                const f32 h = std::clamp(bevel * (0.76f + 0.14f * fine_grain + 0.06f * vein - pit_dip) + (1.0f - bevel) * 0.12f, 0.0f, 1.0f);
                hmap[static_cast<usize>(y) * res + x] = h;

                // Rich dark polished architectural slate/basalt slabs (roughness 0.14..0.26 unlocks full-floor RT glossy reflections!)
                const f32 tone = 0.16f + 0.08f * tile_var + 0.06f * vein + 0.05f * (fine_grain - 0.5f) - pit_dip * 0.14f;
                const f32 r = math::lerp(0.06f, tone * 1.00f, bevel);
                const f32 g = math::lerp(0.06f, tone * 1.02f, bevel);
                const f32 b = math::lerp(0.07f, tone * 1.08f, bevel);

                const f32 rough = std::clamp(math::lerp(0.84f, 0.14f + 0.11f * (1.0f - vein) + 0.09f * fine_grain + pit_dip * 0.35f, bevel), 0.12f, 0.90f);
                const f32 ao_v = std::clamp(math::lerp(0.24f, 0.88f + 0.12f * fine_grain - pit_dip * 0.30f, bevel), 0.15f, 1.0f);

                const usize idx = (static_cast<usize>(y) * res + x) * 4u;
                out.albedo.rgba[idx + 0] = detail::to_u8(r);
                out.albedo.rgba[idx + 1] = detail::to_u8(g);
                out.albedo.rgba[idx + 2] = detail::to_u8(b);
                out.albedo.rgba[idx + 3] = 255u;
                out.mr.rgba[idx + 0] = 0u;
                out.mr.rgba[idx + 1] = detail::to_u8(rough);
                out.mr.rgba[idx + 2] = 0u;
                out.mr.rgba[idx + 3] = 255u;
                out.ao.rgba[idx + 0] = detail::to_u8(ao_v);
                out.ao.rgba[idx + 1] = detail::to_u8(h); // Height in G for 8-step Steep POM!
                out.ao.rgba[idx + 2] = detail::to_u8(ao_v);
                out.ao.rgba[idx + 3] = 255u;
            }
        }
    });
    detail::bake_normals_from_height(hmap, res, 7.5f, out.normal);
    return out;
}

// 2. 4K Brushed CNC Forged Iron / Gunmetal (directional anisotropic lathe brush lines + micro-grain)
inline PbrTextureSet bake_4k_brushed_iron(u32 res = 1024u) {
    PbrTextureSet out;
    out.albedo = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    out.mr     = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    out.ao     = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    std::vector<f32> hmap(static_cast<usize>(res) * res, 0.5f);

    detail::parallel_rows(res, [&](u32 y0, u32 y1) {
        const f32 inv = 1.0f / static_cast<f32>(res);
        for (u32 y = y0; y < y1; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) * inv;
            for (u32 x = 0; x < res; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) * inv;
                // Anisotropic horizontal brush streaks (low U freq, high V freq)
                const f32 streak1 = detail::vnoise_tile(u * 0.25f, v * 4.0f, 32, 101u);
                const f32 streak2 = detail::vnoise_tile(u * 0.50f, v * 8.0f, 64, 137u);
                const f32 patina  = detail::fbm_tile(u, v, 8, 3, 173u);
                const f32 h = std::clamp(0.50f + (streak1 - 0.5f) * 0.34f + (streak2 - 0.5f) * 0.22f + (patina - 0.5f) * 0.14f, 0.0f, 1.0f);
                hmap[static_cast<usize>(y) * res + x] = h;

                const f32 base = 0.54f + 0.12f * (streak1 - 0.5f) + 0.08f * (patina - 0.5f);
                const f32 rough = std::clamp(0.24f + 0.14f * (1.0f - streak1) + 0.08f * patina, 0.12f, 0.48f);
                const usize idx = (static_cast<usize>(y) * res + x) * 4u;
                out.albedo.rgba[idx + 0] = detail::to_u8(base * 0.96f);
                out.albedo.rgba[idx + 1] = detail::to_u8(base * 0.98f);
                out.albedo.rgba[idx + 2] = detail::to_u8(base * 1.03f);
                out.albedo.rgba[idx + 3] = 255u;
                out.mr.rgba[idx + 0] = 0u;
                out.mr.rgba[idx + 1] = detail::to_u8(rough);
                out.mr.rgba[idx + 2] = 255u; // pure metal
                out.mr.rgba[idx + 3] = 255u;
                out.ao.rgba[idx + 0] = detail::to_u8(0.85f + 0.15f * h);
                out.ao.rgba[idx + 1] = detail::to_u8(h);
                out.ao.rgba[idx + 2] = detail::to_u8(0.85f + 0.15f * h);
                out.ao.rgba[idx + 3] = 255u;
            }
        }
    });
    detail::bake_normals_from_height(hmap, res, 4.2f, out.normal);
    return out;
}

// 3. 4K Hand-Hammered Artisan Metal (smooth-blended multi-scale peen facets + pure metallic F0 — ZERO polka-dot spots!)
inline PbrTextureSet bake_4k_hammered_metal(u32 res, Vec3 tint, f32 base_roughness, u32 seed) {
    PbrTextureSet out;
    out.albedo = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    out.mr     = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    out.ao     = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    std::vector<f32> hmap(static_cast<usize>(res) * res, 0.5f);

    // Polynomial smooth-min blends adjacent hammer strikes into realistic liquid-metal curves without sharp hexagonal creases!
    auto smin = [](f32 a, f32 b, f32 k) noexcept -> f32 {
        const f32 h = std::max(k - std::abs(a - b), 0.0f) / k;
        return std::min(a, b) - h * h * k * 0.25f;
    };
    auto smooth_voronoi = [&](f32 u, f32 v, int cells, u32 s, f32 smooth_k) noexcept -> f32 {
        const f32 gx = u * static_cast<f32>(cells);
        const f32 gy = v * static_cast<f32>(cells);
        const int cx = static_cast<int>(std::floor(gx));
        const int cy = static_cast<int>(std::floor(gy));
        f32 d_res = 2.0f;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                int nx = (cx + dx) % cells; if (nx < 0) nx += cells;
                int ny = (cy + dy) % cells; if (ny < 0) ny += cells;
                const f32 px = static_cast<f32>(cx + dx) + 0.18f + 0.64f * detail::hash2(nx, ny, s);
                const f32 py = static_cast<f32>(cy + dy) + 0.18f + 0.64f * detail::hash2(nx, ny, s + 31u);
                const f32 d2 = (gx - px) * (gx - px) + (gy - py) * (gy - py);
                d_res = smin(d_res, d2, smooth_k);
            }
        }
        return std::clamp(d_res, 0.0f, 1.0f);
    };

    detail::parallel_rows(res, [&](u32 y0, u32 y1) {
        const f32 inv = 1.0f / static_cast<f32>(res);
        for (u32 y = y0; y < y1; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) * inv;
            for (u32 x = 0; x < res; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) * inv;
                // Dual-scale overlapping peen dimples (aspect-matched 2:1 on UV sphere so dimples stay round, not stretched!)
                const f32 d_big   = smooth_voronoi(u * 2.0f, v, 14, seed,       0.28f);
                const f32 d_fine  = smooth_voronoi(u * 2.0f, v, 28, seed + 53u, 0.24f);
                const f32 micro   = detail::fbm_tile(u * 2.0f, v, 32, 3, seed + 77u);
                const f32 patina  = detail::fbm_tile(u * 2.0f, v, 8,  3, seed + 131u);

                // Gentle hammered height relief — physical light reflections reveal the dimples, NOT painted dark spots!
                const f32 h = std::clamp(0.42f + d_big * 0.36f + d_fine * 0.16f + (micro - 0.5f) * 0.045f, 0.0f, 1.0f);
                hmap[static_cast<usize>(y) * res + x] = h;

                // Pure uniform metallic F0 albedo (only +-2.5% gentle organic warm sheen — ZERO polka dots or hue shift!)
                const f32 sheen = 0.965f + 0.035f * patina + 0.015f * (micro - 0.5f);
                const f32 rough = std::clamp(base_roughness + 0.045f * (1.0f - patina) + 0.030f * micro, 0.08f, 0.38f);
                const f32 ao_v  = std::clamp(0.95f + 0.05f * d_big, 0.92f, 1.0f);

                const usize idx = (static_cast<usize>(y) * res + x) * 4u;
                out.albedo.rgba[idx + 0] = detail::to_u8(tint.x * sheen);
                out.albedo.rgba[idx + 1] = detail::to_u8(tint.y * sheen);
                out.albedo.rgba[idx + 2] = detail::to_u8(tint.z * sheen);
                out.albedo.rgba[idx + 3] = 255u;
                out.mr.rgba[idx + 0] = 0u;
                out.mr.rgba[idx + 1] = detail::to_u8(rough);
                out.mr.rgba[idx + 2] = 255u; // pure metal
                out.mr.rgba[idx + 3] = 255u;
                out.ao.rgba[idx + 0] = detail::to_u8(ao_v);
                out.ao.rgba[idx + 1] = detail::to_u8(h);
                out.ao.rgba[idx + 2] = detail::to_u8(ao_v);
                out.ao.rgba[idx + 3] = 255u;
            }
        }
    });
    detail::bake_normals_from_height(hmap, res, 1.85f, out.normal);
    return out;
}

// 4. 4K Tactile Architectural Stucco Plaster Wall (fine trowel grain + micro-aggregate pits for warm sunlit grazing!)
inline PbrTextureSet bake_4k_fluted_concrete(u32 res = 1024u) {
    PbrTextureSet out;
    out.albedo = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    out.mr     = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    out.ao     = {res, res, std::vector<u8>(static_cast<usize>(res) * res * 4u, 255u)};
    std::vector<f32> hmap(static_cast<usize>(res) * res, 0.5f);

    detail::parallel_rows(res, [&](u32 y0, u32 y1) {
        const f32 inv = 1.0f / static_cast<f32>(res);
        for (u32 y = y0; y < y1; ++y) {
            const f32 v = (static_cast<f32>(y) + 0.5f) * inv;
            for (u32 x = 0; x < res; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) * inv;
                const f32 trowel = detail::fbm_tile(u, v, 10, 4, 211u);
                const f32 grain  = detail::fbm_tile(u, v, 48, 3, 257u);
                const f32 grit   = detail::vnoise_tile(u, v, 128, 313u);
                const f32 h = std::clamp(0.42f + (trowel - 0.5f) * 0.36f + (grain - 0.5f) * 0.24f + (grit - 0.5f) * 0.14f, 0.0f, 1.0f);
                hmap[static_cast<usize>(y) * res + x] = h;

                // Warm gallery ivory-stucco plaster (catches warm golden IES wall cones & sunlit shadows!)
                const f32 col = 0.74f + 0.10f * (trowel - 0.5f) + 0.08f * (grain - 0.5f) + 0.04f * (grit - 0.5f);
                const f32 ao_v = std::clamp(0.76f + 0.24f * h, 0.55f, 1.0f);
                const usize idx = (static_cast<usize>(y) * res + x) * 4u;
                out.albedo.rgba[idx + 0] = detail::to_u8(col * 1.02f);
                out.albedo.rgba[idx + 1] = detail::to_u8(col * 0.99f);
                out.albedo.rgba[idx + 2] = detail::to_u8(col * 0.94f);
                out.albedo.rgba[idx + 3] = 255u;
                out.mr.rgba[idx + 0] = 0u;
                out.mr.rgba[idx + 1] = detail::to_u8(std::clamp(0.74f + 0.16f * (1.0f - h), 0.58f, 0.94f));
                out.mr.rgba[idx + 2] = 0u;
                out.mr.rgba[idx + 3] = 255u;
                out.ao.rgba[idx + 0] = detail::to_u8(ao_v);
                out.ao.rgba[idx + 1] = detail::to_u8(h);
                out.ao.rgba[idx + 2] = detail::to_u8(ao_v);
                out.ao.rgba[idx + 3] = 255u;
            }
        }
    });
    detail::bake_normals_from_height(hmap, res, 5.2f, out.normal);
    return out;
}

// High-Subdivision UV Sphere (64x48 = 6,144 tris — razor-smooth silhouettes & reflections for 4K showcase!)
inline MeshData make_hero_sphere(f32 radius = 0.62f, int segs = 64, int rings = 48) {
    MeshData m;
    m.vertices.reserve(static_cast<usize>(segs + 1) * (rings + 1));
    m.indices.reserve(static_cast<usize>(segs) * rings * 6u);
    for (int r = 0; r <= rings; ++r) {
        const f32 v = static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 phi = v * math::kPi;
        const f32 sp = std::sin(phi), cp = std::cos(phi);
        for (int s = 0; s <= segs; ++s) {
            const f32 u = static_cast<f32>(s) / static_cast<f32>(segs);
            const f32 theta = u * 2.0f * math::kPi;
            const f32 st = std::sin(theta), ct = std::cos(theta);
            const Vec3 n{sp * ct, cp, sp * st};
            const Vec3 t{-st, 0.0f, ct};
            m.vertices.push_back({n * radius, n, {1.0f, 1.0f, 1.0f, 1.0f}, {u * 2.0f, v}, {t.x, t.y, t.z, 1.0f}});
        }
    }
    const u32 stride = static_cast<u32>(segs + 1);
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segs; ++s) {
            const u32 a = static_cast<u32>(r) * stride + static_cast<u32>(s);
            const u32 b = a + 1u;
            const u32 c = a + stride;
            const u32 d = c + 1u;
            m.indices.insert(m.indices.end(), {a, b, c, b, d, c});
        }
    }
    return m;
}

// High-Detail Water Plane (subdivided 32x20 grid with MAT_WATER = 5.0 in vertex alpha -> live animated ripples + RT reflections!)
inline MeshData make_water_pool_mesh(f32 width, f32 depth, int nx = 32, int nz = 20) {
    MeshData m;
    const Vec4 water_col{0.18f, 0.44f, 0.52f, 5.0f}; // MAT_WATER = 5
    for (int iz = 0; iz <= nz; ++iz) {
        const f32 fz = static_cast<f32>(iz) / static_cast<f32>(nz);
        const f32 z = (fz - 0.5f) * depth;
        for (int ix = 0; ix <= nx; ++ix) {
            const f32 fx = static_cast<f32>(ix) / static_cast<f32>(nx);
            const f32 x = (fx - 0.5f) * width;
            m.vertices.push_back({{x, 0.0f, z}, {0.0f, 1.0f, 0.0f}, water_col, {fx * 4.0f, fz * 2.5f}, {1.0f, 0.0f, 0.0f, 1.0f}});
        }
    }
    const u32 stride = static_cast<u32>(nx + 1);
    for (int iz = 0; iz < nz; ++iz) {
        for (int ix = 0; ix < nx; ++ix) {
            const u32 a = static_cast<u32>(iz) * stride + static_cast<u32>(ix);
            const u32 b = a + 1u;
            const u32 c = a + stride;
            const u32 d = c + 1u;
            m.indices.insert(m.indices.end(), {a, c, b, b, c, d});
        }
    }
    return m;
}

// Distant 360-degree Alpine Mountain Horizon Ring (eliminates empty void on left/right horizons!)
inline MeshData make_mountain_horizon_ring(f32 inner_r = 95.0f, f32 outer_r = 165.0f, int segs = 128, int rings = 6) {
    MeshData m;
    m.vertices.reserve(static_cast<usize>(segs + 1) * (rings + 1));
    m.indices.reserve(static_cast<usize>(segs) * rings * 6u);
    auto ridge_h = [](f32 ang, f32 t_rad) noexcept -> f32 {
        // Multi-harmonic alpine mountain peaks rising naturally from valley floor (t=0) to dramatic silhouette (t=0.75)
        const f32 env = std::sin(std::clamp(t_rad, 0.0f, 1.0f) * math::kPi);
        const f32 h1 = 0.50f + 0.50f * std::sin(ang * 5.0f + 0.7f);
        const f32 h2 = 0.50f + 0.50f * std::sin(ang * 11.0f - 1.3f);
        const f32 h3 = 0.50f + 0.50f * std::cos(ang * 23.0f + 2.1f);
        const f32 sharp = std::pow(h1 * 0.55f + h2 * 0.30f + h3 * 0.15f, 1.45f);
        return env * (4.5f + sharp * 24.0f) - 1.2f;
    };
    for (int r = 0; r <= rings; ++r) {
        const f32 tr = static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 rad = math::lerp(inner_r, outer_r, tr);
        for (int s = 0; s <= segs; ++s) {
            const f32 ts = static_cast<f32>(s) / static_cast<f32>(segs);
            const f32 ang = ts * 2.0f * math::kPi;
            const f32 x = std::cos(ang) * rad;
            const f32 z = std::sin(ang) * rad;
            const f32 y = ridge_h(ang, tr);
            // Approximate inward-facing slope normal
            const f32 y_in = ridge_h(ang, std::max(0.0f, tr - 0.05f));
            const f32 dy = (y - y_in) / std::max(0.05f * (outer_r - inner_r), 1.0f);
            const Vec3 n = math::normalize(Vec3{-std::cos(ang) * dy, 1.0f, -std::sin(ang) * dy});
            // Distant blue-slate alpine rock palette (blends seamlessly into atmospheric haze!)
            const f32 peak = std::clamp((y - 2.0f) / 18.0f, 0.0f, 1.0f);
            const Vec4 col{math::lerp(0.18f, 0.34f, peak), math::lerp(0.26f, 0.42f, peak),
                           math::lerp(0.24f, 0.52f, peak), 1.0f}; // MAT_STONE
            m.vertices.push_back({{x, y, z}, n, col, {ts * 16.0f, tr * 2.0f}, {-std::sin(ang), 0.0f, std::cos(ang), 1.0f}});
        }
    }
    const u32 stride = static_cast<u32>(segs + 1);
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segs; ++s) {
            const u32 a = static_cast<u32>(r) * stride + static_cast<u32>(s);
            const u32 b = a + 1u;
            const u32 c = a + stride;
            const u32 d = c + 1u;
            m.indices.insert(m.indices.end(), {a, b, c, b, d, c});
        }
    }
    return m;
}

} // namespace nova::benchmark
