#include "nova/world/terrain_sculpt.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace nova::world {

namespace {

inline f32 hash2_f32(int ix, int iz, u32 s) noexcept {
    u32 h = static_cast<u32>(ix) * 374761393u + static_cast<u32>(iz) * 668265263u + s * 1442695041u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return static_cast<f32>((h ^ (h >> 16u)) & 0xFFFFu) / 65535.0f;
}

inline f32 vnoise_2d(f32 px, f32 pz, u32 s) noexcept {
    const f32 fx = std::floor(px);
    const f32 fz = std::floor(pz);
    const int ix = static_cast<int>(fx);
    const int iz = static_cast<int>(fz);
    const f32 tx = px - fx;
    const f32 tz = pz - fz;
    const f32 ux = tx * tx * (3.0f - 2.0f * tx);
    const f32 uz = tz * tz * (3.0f - 2.0f * tz);
    const f32 a = hash2_f32(ix, iz, s);
    const f32 b = hash2_f32(ix + 1, iz, s);
    const f32 c = hash2_f32(ix, iz + 1, s);
    const f32 d = hash2_f32(ix + 1, iz + 1, s);
    return math::lerp(math::lerp(a, b, ux), math::lerp(c, d, ux), uz);
}

inline f32 fbm_ridged(f32 x, f32 z, f32 freq, u32 seed, int octaves = 5) noexcept {
    f32 sum = 0.0f;
    f32 a = 0.55f;
    f32 f = freq;
    for (int oct = 0; oct < octaves; ++oct) {
        const f32 n = vnoise_2d(x * f + static_cast<f32>(seed % 97u) * 0.13f,
                                z * f - static_cast<f32>(seed % 89u) * 0.11f,
                                seed + static_cast<u32>(oct * 29));
        const f32 rid = 1.0f - std::abs(n * 2.0f - 1.0f);
        sum += a * (rid * rid * 0.65f + n * 0.35f);
        f *= 2.05f;
        a *= 0.48f;
    }
    return sum;
}

inline f32 fbm_smooth(f32 x, f32 z, f32 freq, u32 seed, int octaves = 4) noexcept {
    f32 sum = 0.0f;
    f32 a = 0.5f;
    f32 norm = 0.0f;
    f32 f = freq;
    for (int oct = 0; oct < octaves; ++oct) {
        sum += a * vnoise_2d(x * f + 17.3f * static_cast<f32>(oct),
                             z * f - 11.7f * static_cast<f32>(oct),
                             seed + static_cast<u32>(oct * 41));
        norm += a;
        f *= 2.02f;
        a *= 0.5f;
    }
    return (norm > 1e-6f) ? (sum / norm) : 0.0f;
}

inline f32 smoothstep_f(f32 e0, f32 e1, f32 x) noexcept {
    const f32 denom = e1 - e0;
    if (std::abs(denom) < 1e-6f) return (x >= e1) ? 1.0f : 0.0f;
    const f32 t = std::clamp((x - e0) / denom, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline constexpr f32 kDegToRad = math::kPi / 180.0f;
inline constexpr u32 kTerrainMagic = 0x5254564Eu; // "NVTR"
inline constexpr u32 kTerrainFormatVersion = 1u;

inline math::Vec4 vec4_scale(const math::Vec4& v, f32 s) noexcept {
    return {v.x * s, v.y * s, v.z * s, v.w * s};
}

inline math::Vec4 vec4_lerp(const math::Vec4& a, const math::Vec4& b, f32 t) noexcept {
    return {
        math::lerp(a.x, b.x, t),
        math::lerp(a.y, b.y, t),
        math::lerp(a.z, b.z, t),
        math::lerp(a.w, b.w, t)
    };
}

} // namespace

TerrainHeightfield::TerrainHeightfield(u32 grid_verts, f32 world_size) {
    init(grid_verts, world_size);
}

void TerrainHeightfield::init(u32 grid_verts, f32 world_size) {
    grid_ = std::clamp(grid_verts, kMinGrid, kMaxGrid);
    size_ = std::max(10.0f, world_size);
    const usize count = static_cast<usize>(grid_) * grid_;
    heights_.assign(count, 0.0f);
    splat_.assign(count, math::Vec4{1.0f, 0.0f, 0.0f, 0.0f});
    undo_stack_.clear();
    redo_stack_.clear();
}

void TerrainHeightfield::resize_grid(u32 new_grid_verts) {
    const u32 ng = std::clamp(new_grid_verts, kMinGrid, kMaxGrid);
    if (ng == grid_ && !empty()) return;
    if (empty()) {
        init(ng, size_);
        return;
    }
    push_undo();
    const usize count = static_cast<usize>(ng) * ng;
    std::vector<f32> new_h(count, 0.0f);
    std::vector<math::Vec4> new_s(count, math::Vec4{1.0f, 0.0f, 0.0f, 0.0f});
    const f32 half = size_ * 0.5f;
    const f32 inv = 1.0f / static_cast<f32>(ng - 1);
    for (u32 iz = 0; iz < ng; ++iz) {
        const f32 lz = -half + static_cast<f32>(iz) * inv * size_;
        for (u32 ix = 0; ix < ng; ++ix) {
            const f32 lx = -half + static_cast<f32>(ix) * inv * size_;
            const usize idx = static_cast<usize>(iz) * ng + ix;
            new_h[idx] = sample_height(lx, lz);
            new_s[idx] = sample_splat(lx, lz);
        }
    }
    grid_ = ng;
    heights_ = std::move(new_h);
    splat_ = std::move(new_s);
}

f32 TerrainHeightfield::height_at_index(u32 ix, u32 iz) const noexcept {
    if (empty()) return 0.0f;
    const u32 cx = std::min(ix, grid_ - 1);
    const u32 cz = std::min(iz, grid_ - 1);
    return heights_[static_cast<usize>(cz) * grid_ + cx];
}

math::Vec4 TerrainHeightfield::splat_at_index(u32 ix, u32 iz) const noexcept {
    if (empty()) return {1.0f, 0.0f, 0.0f, 0.0f};
    const u32 cx = std::min(ix, grid_ - 1);
    const u32 cz = std::min(iz, grid_ - 1);
    return splat_[static_cast<usize>(cz) * grid_ + cx];
}

f32 TerrainHeightfield::min_height() const noexcept {
    if (heights_.empty()) return 0.0f;
    f32 lo = heights_[0];
    for (f32 h : heights_) {
        if (h < lo) lo = h;
    }
    return lo;
}

f32 TerrainHeightfield::max_height() const noexcept {
    if (heights_.empty()) return 0.0f;
    f32 hi = heights_[0];
    for (f32 h : heights_) {
        if (h > hi) hi = h;
    }
    return hi;
}

f32 TerrainHeightfield::sample_height(f32 lx, f32 lz) const noexcept {
    if (empty()) return 0.0f;
    const f32 half = size_ * 0.5f;
    const f32 fx = std::clamp((lx + half) / size_, 0.0f, 1.0f) * static_cast<f32>(grid_ - 1);
    const f32 fz = std::clamp((lz + half) / size_, 0.0f, 1.0f) * static_cast<f32>(grid_ - 1);
    const u32 x0 = std::min(static_cast<u32>(fx), grid_ - 1);
    const u32 z0 = std::min(static_cast<u32>(fz), grid_ - 1);
    const u32 x1 = std::min(x0 + 1, grid_ - 1);
    const u32 z1 = std::min(z0 + 1, grid_ - 1);
    const f32 tx = fx - static_cast<f32>(x0);
    const f32 tz = fz - static_cast<f32>(z0);

    // Match the exact triangle diagonal used by build_mesh_samples: (a, c, d) and (a, d, b)
    const f32 h00 = height_at_index(x0, z0); // a
    const f32 h10 = height_at_index(x1, z0); // b
    const f32 h01 = height_at_index(x0, z1); // c
    const f32 h11 = height_at_index(x1, z1); // d
    if (tz >= tx) {
        // Lower-left triangle (a, c, d)
        return h00 + (h11 - h01) * tx + (h01 - h00) * tz;
    }
    // Upper-right triangle (a, d, b)
    return h00 + (h10 - h00) * tx + (h11 - h10) * tz;
}

math::Vec3 TerrainHeightfield::sample_normal(f32 lx, f32 lz) const noexcept {
    if (empty()) return {0.0f, 1.0f, 0.0f};
    const f32 e = std::max(0.15f, cell_size() * 0.75f);
    const f32 hx0 = sample_height(lx - e, lz);
    const f32 hx1 = sample_height(lx + e, lz);
    const f32 hz0 = sample_height(lx, lz - e);
    const f32 hz1 = sample_height(lx, lz + e);
    return math::normalize(math::Vec3{hx0 - hx1, 2.0f * e, hz0 - hz1});
}

math::Vec4 TerrainHeightfield::sample_splat(f32 lx, f32 lz) const noexcept {
    if (empty()) return {1.0f, 0.0f, 0.0f, 0.0f};
    const f32 half = size_ * 0.5f;
    const f32 fx = std::clamp((lx + half) / size_, 0.0f, 1.0f) * static_cast<f32>(grid_ - 1);
    const f32 fz = std::clamp((lz + half) / size_, 0.0f, 1.0f) * static_cast<f32>(grid_ - 1);
    const u32 x0 = std::min(static_cast<u32>(fx), grid_ - 1);
    const u32 z0 = std::min(static_cast<u32>(fz), grid_ - 1);
    const u32 x1 = std::min(x0 + 1, grid_ - 1);
    const u32 z1 = std::min(z0 + 1, grid_ - 1);
    const f32 tx = fx - static_cast<f32>(x0);
    const f32 tz = fz - static_cast<f32>(z0);

    const math::Vec4 s00 = splat_at_index(x0, z0);
    const math::Vec4 s10 = splat_at_index(x1, z0);
    const math::Vec4 s01 = splat_at_index(x0, z1);
    const math::Vec4 s11 = splat_at_index(x1, z1);
    const math::Vec4 sx0 = vec4_lerp(s00, s10, tx);
    const math::Vec4 sx1 = vec4_lerp(s01, s11, tx);
    math::Vec4 r = vec4_lerp(sx0, sx1, tz);
    const f32 sum = r.x + r.y + r.z + r.w;
    if (sum > 1e-5f) r = vec4_scale(r, 1.0f / sum);
    else r = {1.0f, 0.0f, 0.0f, 0.0f};
    return r;
}

bool TerrainHeightfield::raycast(const math::Vec3& local_o, const math::Vec3& local_d,
                                 f32 max_dist, math::Vec3& out_hit) const noexcept {
    if (empty()) return false;
    const f32 half = size_ * 0.5f;
    const f32 hmin = min_height() - 2.0f;
    const f32 hmax = max_height() + 2.0f;

    // Slab AABB test in terrain local space
    f32 tmin = 0.0f;
    f32 tmax = max_dist;
    const f32 bmin[3] = {-half, hmin, -half};
    const f32 bmax[3] = { half, hmax,  half};
    const f32 orig[3] = {local_o.x, local_o.y, local_o.z};
    const f32 dir[3]  = {local_d.x, local_d.y, local_d.z};
    for (int a = 0; a < 3; ++a) {
        if (std::abs(dir[a]) < 1e-7f) {
            if (orig[a] < bmin[a] || orig[a] > bmax[a]) return false;
        } else {
            const f32 inv = 1.0f / dir[a];
            f32 t0 = (bmin[a] - orig[a]) * inv;
            f32 t1 = (bmax[a] - orig[a]) * inv;
            if (t0 > t1) std::swap(t0, t1);
            tmin = std::max(tmin, t0);
            tmax = std::min(tmax, t1);
            if (tmin > tmax) return false;
        }
    }

    const f32 step = std::max(0.25f, cell_size() * 0.45f);
    f32 prev_t = tmin;
    math::Vec3 prev_p = local_o + local_d * prev_t;
    f32 prev_diff = prev_p.y - sample_height(prev_p.x, prev_p.z);

    if (prev_diff <= 0.0f) {
        // Ray enters inside/below surface (e.g. from the side) — clamp on surface if close
        if (std::abs(prev_diff) <= step * 2.0f) {
            out_hit = {prev_p.x, sample_height(prev_p.x, prev_p.z), prev_p.z};
            return true;
        }
    }

    for (f32 t = tmin + step; t <= tmax + step; t += step) {
        const f32 ct = std::min(t, tmax);
        const math::Vec3 p = local_o + local_d * ct;
        const f32 diff = p.y - sample_height(p.x, p.z);
        if (prev_diff >= 0.0f && diff <= 0.0f) {
            // 10-iteration binary refinement for sub-millimeter precision
            f32 lo = prev_t;
            f32 hi = ct;
            for (int iter = 0; iter < 10; ++iter) {
                const f32 mid = 0.5f * (lo + hi);
                const math::Vec3 mp = local_o + local_d * mid;
                if (mp.y - sample_height(mp.x, mp.z) > 0.0f) lo = mid;
                else hi = mid;
            }
            const f32 hit_t = 0.5f * (lo + hi);
            const math::Vec3 hp = local_o + local_d * hit_t;
            out_hit = {
                std::clamp(hp.x, -half, half),
                sample_height(hp.x, hp.z),
                std::clamp(hp.z, -half, half)
            };
            return true;
        }
        prev_t = ct;
        prev_diff = diff;
        if (ct >= tmax) break;
    }
    return false;
}

f32 TerrainHeightfield::eval_falloff(f32 t, TerrainFalloff curve) noexcept {
    const f32 ct = std::clamp(t, 0.0f, 1.0f);
    switch (curve) {
    case TerrainFalloff::Smooth: {
        const f32 inv = 1.0f - ct;
        return inv * inv * (3.0f - 2.0f * inv);
    }
    case TerrainFalloff::Linear:
        return 1.0f - ct;
    case TerrainFalloff::Spherical:
        return std::sqrt(std::max(0.0f, 1.0f - ct * ct));
    case TerrainFalloff::Sharp: {
        const f32 inv = 1.0f - ct;
        return inv * inv * inv;
    }
    case TerrainFalloff::Plateau: {
        if (ct <= 0.55f) return 1.0f;
        const f32 u = (ct - 0.55f) / 0.45f;
        const f32 inv = 1.0f - u;
        return inv * inv * (3.0f - 2.0f * inv);
    }
    default:
        return 1.0f - ct;
    }
}

void TerrainHeightfield::generate_preset(TerrainPreset preset, f32 amp, f32 freq, f32 seed) {
    if (empty()) init(129, size_);
    const f32 half = size_ * 0.5f;
    const f32 inv = 1.0f / static_cast<f32>(grid_ - 1);
    const u32 s = static_cast<u32>(std::max(1.0f, seed * 17.0f));

    for (u32 iz = 0; iz < grid_; ++iz) {
        const f32 tz = static_cast<f32>(iz) * inv;
        const f32 z = -half + tz * size_;
        for (u32 ix = 0; ix < grid_; ++ix) {
            const f32 tx = static_cast<f32>(ix) * inv;
            const f32 x = -half + tx * size_;
            f32 y = 0.0f;

            switch (preset) {
            case TerrainPreset::Alpine: {
                // Compatible with craft_terrain_height: flat playable center clearing + ridged perimeter peaks
                f32 sum = 0.0f, a = 0.55f, f = freq;
                for (int oct = 0; oct < 5; ++oct) {
                    const f32 n = vnoise_2d(x * f + seed * 3.1f, z * f - seed * 1.9f, s + static_cast<u32>(oct * 29));
                    const f32 rid = 1.0f - std::abs(n * 2.0f - 1.0f);
                    sum += a * (rid * rid * 0.65f + n * 0.35f);
                    f *= 2.05f;
                    a *= 0.48f;
                }
                const f32 dist = std::hypot(x, z);
                const f32 clearing = std::clamp((dist - 12.0f) / 18.0f, 0.0f, 1.0f);
                const f32 rim_boost = 1.0f + std::clamp((dist - 22.0f) / 38.0f, 0.0f, 1.8f);
                y = (sum - 0.18f) * amp * (0.015f + 0.985f * clearing * clearing) * rim_boost;
                break;
            }
            case TerrainPreset::Hills: {
                const f32 n1 = fbm_smooth(x, z, freq * 0.85f, s, 4);
                const f32 n2 = fbm_smooth(x + 31.0f, z - 19.0f, freq * 2.1f, s + 73u, 3);
                y = ((n1 - 0.35f) * 0.82f + (n2 - 0.5f) * 0.18f) * amp;
                break;
            }
            case TerrainPreset::Canyon: {
                const f32 meander = std::sin(z * 0.045f + seed * 0.3f) * (size_ * 0.14f);
                const f32 d_river = std::abs(x - meander);
                const f32 gorge = smoothstep_f(size_ * 0.06f, size_ * 0.24f, d_river);
                const f32 raw_h = gorge * amp * (0.68f + 0.38f * fbm_ridged(x, z, freq * 1.15f, s, 4));
                // Stepped sandstone mesa strata
                const f32 step_h = std::max(1.8f, amp * 0.14f);
                const f32 q = std::floor(raw_h / step_h);
                const f32 frac = (raw_h / step_h) - q;
                const f32 strata = (q + smoothstep_f(0.15f, 0.85f, frac)) * step_h;
                y = math::lerp(raw_h, strata, 0.58f) - amp * 0.12f;
                break;
            }
            case TerrainPreset::Island: {
                const f32 r_norm = std::hypot(x, z) / std::max(1.0f, half * 0.92f);
                const f32 coast_warp = (fbm_smooth(x, z, freq * 1.4f, s + 19u, 3) - 0.5f) * 0.25f;
                const f32 mask = 1.0f - smoothstep_f(0.18f, 0.95f, r_norm + coast_warp);
                const f32 peak = fbm_ridged(x, z, freq * 1.1f, s, 5);
                y = (mask * mask * (0.45f + 0.85f * peak) - 0.10f) * amp;
                break;
            }
            case TerrainPreset::Dunes: {
                const f32 warp = fbm_smooth(x, z, freq * 0.9f, s + 5u, 3) * 14.0f;
                const f32 wave = std::sin((x * 0.78f + z * 0.62f + warp) * (freq * 7.5f));
                // Asymmetric wind-sculpted dune crests
                const f32 crest = 1.0f - std::abs(wave);
                const f32 ridge = std::pow(std::clamp(crest, 0.0f, 1.0f), 1.35f);
                const f32 macro = fbm_smooth(x, z, freq * 0.45f, s + 99u, 3);
                y = (ridge * 0.62f + macro * 0.38f - 0.25f) * amp * 0.65f;
                break;
            }
            case TerrainPreset::Flat:
            default:
                y = 0.0f;
                break;
            }
            heights_[static_cast<usize>(iz) * grid_ + ix] = y;
        }
    }

    if (preset == TerrainPreset::Dunes) {
        // Warm desert sand/dirt splat default for Dunes
        for (u32 iz = 0; iz < grid_; ++iz) {
            for (u32 ix = 0; ix < grid_; ++ix) {
                const math::Vec3 n = compute_grid_normal(ix, iz);
                const f32 slope = 1.0f - std::clamp(n.y, 0.0f, 1.0f);
                const usize idx = static_cast<usize>(iz) * grid_ + ix;
                splat_[idx] = {0.02f, 0.82f, std::clamp(slope * 1.8f, 0.0f, 0.55f), 0.10f};
                normalize_splat_at(idx);
            }
        }
    } else if (preset == TerrainPreset::Flat) {
        splat_.assign(heights_.size(), math::Vec4{0.85f, 0.15f, 0.0f, 0.0f});
    } else {
        auto_paint_biomes(0.68f);
    }
}

void TerrainHeightfield::normalize_splat_at(usize idx) noexcept {
    math::Vec4& s = splat_[idx];
    s.x = std::max(0.0f, s.x);
    s.y = std::max(0.0f, s.y);
    s.z = std::max(0.0f, s.z);
    s.w = std::max(0.0f, s.w);
    const f32 sum = s.x + s.y + s.z + s.w;
    if (sum > 1e-5f) {
        s = vec4_scale(s, 1.0f / sum);
    } else {
        s = {1.0f, 0.0f, 0.0f, 0.0f};
    }
}

void TerrainHeightfield::auto_biome_vertex(u32 ix, u32 iz, f32 h_min, f32 h_span,
                                           f32 snow_line_ratio, f32 blend_alpha) noexcept {
    const usize idx = static_cast<usize>(iz) * grid_ + ix;
    const f32 h = heights_[idx];
    const f32 h_norm = (h_span > 0.25f) ? std::clamp((h - h_min) / h_span, 0.0f, 1.0f) : 0.0f;
    const math::Vec3 n = compute_grid_normal(ix, iz);
    const f32 slope = 1.0f - std::clamp(n.y, 0.0f, 1.0f);

    const f32 half = size_ * 0.5f;
    const f32 inv = 1.0f / static_cast<f32>(grid_ - 1);
    const f32 x = -half + static_cast<f32>(ix) * inv * size_;
    const f32 z = -half + static_cast<f32>(iz) * inv * size_;
    const f32 macro = vnoise_2d(x * 0.055f, z * 0.055f, 313u);

    // Rock dominates steep cliffs (> ~28 deg) and craggy ridges
    const f32 rock_w = smoothstep_f(0.11f, 0.30f, slope + (macro - 0.5f) * 0.08f);
    // Snow crowns high elevations except vertical cliff faces
    const f32 snow_thresh = std::clamp(snow_line_ratio, 0.35f, 0.92f);
    const f32 snow_w = (h_span > 4.0f)
                           ? smoothstep_f(snow_thresh - 0.08f, snow_thresh + 0.14f, h_norm + (macro - 0.5f) * 0.12f) *
                                 (1.0f - smoothstep_f(0.28f, 0.50f, slope))
                           : 0.0f;
    // Dirt gathers in dry patches, shorelines, and mid-slopes
    const f32 dirt_w = std::clamp(0.16f + smoothstep_f(0.06f, 0.20f, slope) * 0.45f + (0.5f - macro) * 0.35f, 0.0f, 0.85f) *
                       (1.0f - rock_w * 0.85f) * (1.0f - snow_w);
    // Grass blankets valleys and gentle hillsides
    const f32 grass_w = std::max(0.0f, 1.0f - std::min(1.0f, rock_w + snow_w + dirt_w * 0.85f));

    math::Vec4 target{grass_w, dirt_w, rock_w, snow_w};
    const f32 tsum = target.x + target.y + target.z + target.w;
    if (tsum > 1e-5f) target = vec4_scale(target, 1.0f / tsum);
    else target = {1.0f, 0.0f, 0.0f, 0.0f};

    if (blend_alpha >= 0.999f) {
        splat_[idx] = target;
    } else {
        splat_[idx] = vec4_lerp(splat_[idx], target, blend_alpha);
        normalize_splat_at(idx);
    }
}

void TerrainHeightfield::auto_paint_biomes(f32 snow_line_ratio) {
    if (empty()) return;
    const f32 h_min = min_height();
    const f32 h_max = max_height();
    const f32 h_span = std::max(0.01f, h_max - h_min);
    for (u32 iz = 0; iz < grid_; ++iz) {
        for (u32 ix = 0; ix < grid_; ++ix) {
            auto_biome_vertex(ix, iz, h_min, h_span, snow_line_ratio, 1.0f);
        }
    }
}

void TerrainHeightfield::flatten_all(f32 target_y) {
    if (empty()) return;
    push_undo();
    std::fill(heights_.begin(), heights_.end(), target_y);
}

void TerrainHeightfield::apply_global_erosion(u32 iterations, f32 talus_deg, f32 rate) {
    if (empty() || iterations == 0) return;
    push_undo();
    const f32 cell = cell_size();
    const f32 talus_h = std::tan(std::clamp(talus_deg, 10.0f, 75.0f) * kDegToRad) * cell;
    const f32 k = std::clamp(rate, 0.05f, 0.5f);
    std::vector<f32> delta(heights_.size(), 0.0f);

    static constexpr int dx[4] = {-1, 1, 0, 0};
    static constexpr int dz[4] = {0, 0, -1, 1};

    for (u32 it = 0; it < iterations; ++it) {
        std::fill(delta.begin(), delta.end(), 0.0f);
        for (u32 iz = 1; iz + 1 < grid_; ++iz) {
            for (u32 ix = 1; ix + 1 < grid_; ++ix) {
                const usize idx = static_cast<usize>(iz) * grid_ + ix;
                const f32 h = heights_[idx];
                f32 max_d = 0.0f;
                f32 total_d = 0.0f;
                f32 diffs[4]{};
                for (int n = 0; n < 4; ++n) {
                    const usize nidx = static_cast<usize>(static_cast<int>(iz) + dz[n]) * grid_ +
                                       static_cast<usize>(static_cast<int>(ix) + dx[n]);
                    const f32 d = h - heights_[nidx];
                    if (d > talus_h) {
                        diffs[n] = d;
                        total_d += d;
                        if (d > max_d) max_d = d;
                    }
                }
                if (total_d > 1e-5f) {
                    const f32 transfer = k * (max_d - talus_h);
                    delta[idx] -= transfer;
                    for (int n = 0; n < 4; ++n) {
                        if (diffs[n] > 0.0f) {
                            const usize nidx = static_cast<usize>(static_cast<int>(iz) + dz[n]) * grid_ +
                                               static_cast<usize>(static_cast<int>(ix) + dx[n]);
                            delta[nidx] += transfer * (diffs[n] / total_d);
                        }
                    }
                }
            }
        }
        for (usize i = 0; i < heights_.size(); ++i) {
            heights_[i] += delta[i];
        }
    }
    auto_paint_biomes(0.68f);
}

TerrainDirtyRect TerrainHeightfield::apply_brush(f32 lx, f32 lz, const TerrainBrushSettings& brush,
                                                 f32 dt, bool invert, u32 stroke_seed) {
    TerrainDirtyRect dirty{};
    if (empty()) return dirty;

    const f32 radius = std::clamp(brush.radius, 0.5f, size_ * 0.75f);
    const f32 half = size_ * 0.5f;
    const f32 cell = cell_size();
    const f32 inv_size = 1.0f / size_;

    const int min_ix = std::max(0, static_cast<int>(std::floor(((lx - radius) + half) * inv_size * static_cast<f32>(grid_ - 1))));
    const int max_ix = std::min(static_cast<int>(grid_ - 1), static_cast<int>(std::ceil(((lx + radius) + half) * inv_size * static_cast<f32>(grid_ - 1))));
    const int min_iz = std::max(0, static_cast<int>(std::floor(((lz - radius) + half) * inv_size * static_cast<f32>(grid_ - 1))));
    const int max_iz = std::min(static_cast<int>(grid_ - 1), static_cast<int>(std::ceil(((lz + radius) + half) * inv_size * static_cast<f32>(grid_ - 1))));
    if (min_ix > max_ix || min_iz > max_iz) return dirty;

    dirty.expand(static_cast<u32>(min_ix), static_cast<u32>(max_ix),
                 static_cast<u32>(min_iz), static_cast<u32>(max_iz));

    const f32 clamped_dt = std::clamp(dt, 0.001f, 0.1f);
    const f32 strength = std::clamp(brush.strength, 0.01f, 3.0f);
    TerrainBrushKind kind = brush.kind;
    if (invert) {
        if (kind == TerrainBrushKind::Raise) kind = TerrainBrushKind::Lower;
        else if (kind == TerrainBrushKind::Lower) kind = TerrainBrushKind::Raise;
    }

    const u32 rw = static_cast<u32>(max_ix - min_ix + 1);
    const u32 rh = static_cast<u32>(max_iz - min_iz + 1);

    // Pre-snapshot local heights when kernel reads neighbors (Smooth / Erode)
    std::vector<f32> src_h;
    if (kind == TerrainBrushKind::Smooth || kind == TerrainBrushKind::Erode) {
        src_h = heights_;
    }

    const f32 talus_h = std::tan(std::clamp(brush.erosion_talus, 10.0f, 75.0f) * kDegToRad) * cell;
    const f32 h_min = min_height();
    const f32 h_span = std::max(0.01f, max_height() - h_min);

    for (int iz = min_iz; iz <= max_iz; ++iz) {
        const f32 vz = -half + static_cast<f32>(iz) * cell;
        for (int ix = min_ix; ix <= max_ix; ++ix) {
            const f32 vx = -half + static_cast<f32>(ix) * cell;
            const f32 dist = std::hypot(vx - lx, vz - lz);
            if (dist >= radius) continue;

            const f32 w = eval_falloff(dist / radius, brush.falloff);
            if (w <= 1e-5f) continue;

            const usize idx = static_cast<usize>(iz) * grid_ + static_cast<usize>(ix);
            f32& h = heights_[idx];
            bool height_changed = true;

            switch (kind) {
            case TerrainBrushKind::Raise:
                h += w * strength * 12.0f * clamped_dt;
                break;

            case TerrainBrushKind::Lower:
                h -= w * strength * 12.0f * clamped_dt;
                break;

            case TerrainBrushKind::Smooth: {
                f32 sum = 0.0f;
                f32 wsum = 0.0f;
                for (int dz = -1; dz <= 1; ++dz) {
                    const int nz = std::clamp(iz + dz, 0, static_cast<int>(grid_ - 1));
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = std::clamp(ix + dx, 0, static_cast<int>(grid_ - 1));
                        const f32 kw = (dx == 0 && dz == 0) ? 4.0f : ((dx == 0 || dz == 0) ? 2.0f : 1.0f);
                        sum += src_h[static_cast<usize>(nz) * grid_ + static_cast<usize>(nx)] * kw;
                        wsum += kw;
                    }
                }
                const f32 avg = sum / wsum;
                const f32 alpha = std::clamp(w * strength * 8.0f * clamped_dt, 0.0f, 0.85f);
                h = math::lerp(h, avg, alpha);
                break;
            }

            case TerrainBrushKind::Flatten: {
                const f32 alpha = std::clamp(w * strength * 9.0f * clamped_dt, 0.0f, 0.95f);
                h = math::lerp(h, brush.target_height, alpha);
                break;
            }

            case TerrainBrushKind::Terrace: {
                const f32 step_h = std::max(0.25f, brush.terrace_step);
                const f32 q = std::round(h / step_h) * step_h;
                const f32 alpha = std::clamp(w * strength * 7.5f * clamped_dt, 0.0f, 0.90f);
                h = math::lerp(h, q, alpha);
                break;
            }

            case TerrainBrushKind::Noise: {
                const f32 n = fbm_ridged(vx, vz, std::clamp(brush.noise_freq, 0.02f, 0.8f), 701u + stroke_seed, 4);
                const f32 signed_n = (n - 0.38f) * (invert ? -1.0f : 1.0f);
                h += w * strength * signed_n * 16.0f * clamped_dt;
                break;
            }

            case TerrainBrushKind::Erode: {
                static constexpr int ndx[4] = {-1, 1, 0, 0};
                static constexpr int ndz[4] = {0, 0, -1, 1};
                const f32 hc = src_h[idx];
                f32 max_d = 0.0f;
                f32 total_d = 0.0f;
                f32 diffs[4]{};
                for (int k = 0; k < 4; ++k) {
                    const int nx = std::clamp(ix + ndx[k], 0, static_cast<int>(grid_ - 1));
                    const int nz = std::clamp(iz + ndz[k], 0, static_cast<int>(grid_ - 1));
                    const f32 d = hc - src_h[static_cast<usize>(nz) * grid_ + static_cast<usize>(nx)];
                    if (d > talus_h) {
                        diffs[k] = d;
                        total_d += d;
                        if (d > max_d) max_d = d;
                    }
                }
                if (total_d > 1e-5f) {
                    const f32 move = std::min(0.45f, w * strength * 6.0f * clamped_dt) * (max_d - talus_h);
                    heights_[idx] -= move;
                    for (int k = 0; k < 4; ++k) {
                        if (diffs[k] > 0.0f) {
                            const int nx = std::clamp(ix + ndx[k], 0, static_cast<int>(grid_ - 1));
                            const int nz = std::clamp(iz + ndz[k], 0, static_cast<int>(grid_ - 1));
                            const usize nidx = static_cast<usize>(nz) * grid_ + static_cast<usize>(nx);
                            heights_[nidx] += move * (diffs[k] / total_d);
                        }
                    }
                    // Expose rock on eroded slopes and deposit dirt downslope
                    splat_[idx].z += w * strength * 1.4f * clamped_dt;
                    normalize_splat_at(idx);
                }
                break;
            }

            case TerrainBrushKind::Paint: {
                height_changed = false;
                const f32 p_alpha = std::clamp(w * strength * 4.5f * clamped_dt, 0.0f, 1.0f);
                math::Vec4 target{0.0f, 0.0f, 0.0f, 0.0f};
                switch (brush.paint_layer) {
                case TerrainLayer::Grass: target.x = 1.0f; break;
                case TerrainLayer::Dirt:  target.y = 1.0f; break;
                case TerrainLayer::Rock:  target.z = 1.0f; break;
                case TerrainLayer::Snow:  target.w = 1.0f; break;
                default: target.x = 1.0f; break;
                }
                splat_[idx] = vec4_lerp(splat_[idx], target, p_alpha);
                normalize_splat_at(idx);
                break;
            }

            default:
                height_changed = false;
                break;
            }

            if (height_changed) {
                h = std::clamp(h, -120.0f, 220.0f);
                if (brush.auto_biome_on_sculpt && kind != TerrainBrushKind::Erode) {
                    auto_biome_vertex(static_cast<u32>(ix), static_cast<u32>(iz), h_min, h_span, 0.68f,
                                      std::clamp(w * 0.35f, 0.0f, 0.45f));
                }
            }
        }
    }

    (void)rw;
    (void)rh;
    return dirty;
}

TerrainDirtyRect TerrainHeightfield::apply_ramp(const math::Vec2& start_xz, const math::Vec2& end_xz,
                                                f32 half_width, f32 strength, bool paint_dirt) {
    TerrainDirtyRect dirty{};
    if (empty()) return dirty;

    const math::Vec2 ab{end_xz.x - start_xz.x, end_xz.y - start_xz.y};
    const f32 len_sq = ab.x * ab.x + ab.y * ab.y;
    if (len_sq < 0.04f) return dirty;

    const f32 h0 = sample_height(start_xz.x, start_xz.y);
    const f32 h1 = sample_height(end_xz.x, end_xz.y);
    const f32 hw = std::clamp(half_width, 1.0f, size_ * 0.4f);
    const f32 outer = hw * 1.9f;
    const f32 str = std::clamp(strength, 0.05f, 1.0f);

    const f32 half = size_ * 0.5f;
    const f32 cell = cell_size();
    const f32 inv_size = 1.0f / size_;

    const f32 min_x = std::min(start_xz.x, end_xz.x) - outer;
    const f32 max_x = std::max(start_xz.x, end_xz.x) + outer;
    const f32 min_z = std::min(start_xz.y, end_xz.y) - outer;
    const f32 max_z = std::max(start_xz.y, end_xz.y) + outer;

    const int min_ix = std::max(0, static_cast<int>(std::floor((min_x + half) * inv_size * static_cast<f32>(grid_ - 1))));
    const int max_ix = std::min(static_cast<int>(grid_ - 1), static_cast<int>(std::ceil((max_x + half) * inv_size * static_cast<f32>(grid_ - 1))));
    const int min_iz = std::max(0, static_cast<int>(std::floor((min_z + half) * inv_size * static_cast<f32>(grid_ - 1))));
    const int max_iz = std::min(static_cast<int>(grid_ - 1), static_cast<int>(std::ceil((max_z + half) * inv_size * static_cast<f32>(grid_ - 1))));
    if (min_ix > max_ix || min_iz > max_iz) return dirty;

    dirty.expand(static_cast<u32>(min_ix), static_cast<u32>(max_ix),
                 static_cast<u32>(min_iz), static_cast<u32>(max_iz));

    for (int iz = min_iz; iz <= max_iz; ++iz) {
        const f32 vz = -half + static_cast<f32>(iz) * cell;
        for (int ix = min_ix; ix <= max_ix; ++ix) {
            const f32 vx = -half + static_cast<f32>(ix) * cell;
            const math::Vec2 ap{vx - start_xz.x, vz - start_xz.y};
            const f32 proj = (ap.x * ab.x + ap.y * ab.y) / len_sq;
            const f32 clamped_t = std::clamp(proj, 0.0f, 1.0f);
            const math::Vec2 closest{start_xz.x + ab.x * clamped_t, start_xz.y + ab.y * clamped_t};
            const f32 dist = std::hypot(vx - closest.x, vz - closest.y);
            if (dist >= outer) continue;

            // Flat road deck inside hw, smooth banked shoulder between hw and outer
            const f32 side_w = (dist <= hw) ? 1.0f : (1.0f - smoothstep_f(hw, outer, dist));
            const f32 target_y = math::lerp(h0, h1, clamped_t);
            const usize idx = static_cast<usize>(iz) * grid_ + static_cast<usize>(ix);
            heights_[idx] = math::lerp(heights_[idx], target_y, side_w * str);

            if (paint_dirt) {
                const f32 road_paint = (dist <= hw * 0.92f) ? 0.92f : (1.0f - smoothstep_f(hw * 0.85f, hw * 1.35f, dist)) * 0.75f;
                if (road_paint > 0.01f) {
                    splat_[idx] = vec4_lerp(splat_[idx], math::Vec4{0.04f, 0.90f, 0.06f, 0.0f}, road_paint);
                    normalize_splat_at(idx);
                }
            }
        }
    }
    return dirty;
}

math::Vec3 TerrainHeightfield::compute_grid_normal(u32 ix, u32 iz) const noexcept {
    const u32 xm = (ix > 0) ? (ix - 1) : 0;
    const u32 xp = (ix + 1 < grid_) ? (ix + 1) : (grid_ - 1);
    const u32 zm = (iz > 0) ? (iz - 1) : 0;
    const u32 zp = (iz + 1 < grid_) ? (iz + 1) : (grid_ - 1);
    const f32 cell = cell_size();
    const f32 dx_span = static_cast<f32>(xp - xm) * cell;
    const f32 dz_span = static_cast<f32>(zp - zm) * cell;
    const f32 dhx = (height_at_index(xp, iz) - height_at_index(xm, iz)) / std::max(1e-4f, dx_span);
    const f32 dhz = (height_at_index(ix, zp) - height_at_index(ix, zm)) / std::max(1e-4f, dz_span);
    return math::normalize(math::Vec3{-dhx, 1.0f, -dhz});
}

math::Vec3 TerrainHeightfield::compute_biome_rgb(u32 ix, u32 iz, const math::Vec3& normal) const noexcept {
    const usize idx = static_cast<usize>(iz) * grid_ + ix;
    const math::Vec4 sp = splat_[idx];
    const f32 half = size_ * 0.5f;
    const f32 cell = cell_size();
    const f32 x = -half + static_cast<f32>(ix) * cell;
    const f32 z = -half + static_cast<f32>(iz) * cell;
    const f32 micro = vnoise_2d(x * 0.14f, z * 0.14f, 911u);
    const f32 slope = 1.0f - std::clamp(normal.y, 0.0f, 1.0f);

    // Rich physically calibrated linear albedos for NOVA's PBR + Lumina RT lighting
    const math::Vec3 c_grass = math::lerp(math::Vec3{0.10f, 0.22f, 0.06f}, math::Vec3{0.21f, 0.32f, 0.10f}, micro);
    const math::Vec3 c_dirt  = math::lerp(math::Vec3{0.26f, 0.18f, 0.11f}, math::Vec3{0.44f, 0.31f, 0.19f}, micro);
    const math::Vec3 c_rock  = math::lerp(math::Vec3{0.11f, 0.12f, 0.14f}, math::Vec3{0.28f, 0.27f, 0.25f},
                                          std::clamp(micro * 0.7f + slope * 0.45f, 0.0f, 1.0f));
    const math::Vec3 c_snow  = math::lerp(math::Vec3{0.78f, 0.84f, 0.92f}, math::Vec3{0.94f, 0.96f, 0.99f}, micro);

    return c_grass * sp.x + c_dirt * sp.y + c_rock * sp.z + c_snow * sp.w;
}

void TerrainHeightfield::build_mesh_samples(std::vector<TerrainVertexSample>& out_verts,
                                            std::vector<u32>& out_indices) const {
    out_verts.clear();
    out_indices.clear();
    if (empty()) return;

    const u32 segs = grid_ - 1;
    const f32 half = size_ * 0.5f;
    const f32 cell = cell_size();
    const f32 uv_rep = size_ * 0.14f;
    const f32 inv_segs = 1.0f / static_cast<f32>(segs);

    out_verts.resize(static_cast<usize>(grid_) * grid_);
    for (u32 iz = 0; iz < grid_; ++iz) {
        const f32 tz = static_cast<f32>(iz) * inv_segs;
        const f32 z = -half + static_cast<f32>(iz) * cell;
        for (u32 ix = 0; ix < grid_; ++ix) {
            const f32 tx = static_cast<f32>(ix) * inv_segs;
            const f32 x = -half + static_cast<f32>(ix) * cell;
            const usize idx = static_cast<usize>(iz) * grid_ + ix;
            const f32 y = heights_[idx];
            const math::Vec3 n = compute_grid_normal(ix, iz);
            const u32 xm = (ix > 0) ? (ix - 1) : 0;
            const u32 xp = (ix + 1 < grid_) ? (ix + 1) : (grid_ - 1);
            const f32 dhx = (height_at_index(xp, iz) - height_at_index(xm, iz)) / std::max(1e-4f, static_cast<f32>(xp - xm) * cell);
            const math::Vec3 t = math::normalize(math::Vec3{1.0f, dhx, 0.0f});

            out_verts[idx] = TerrainVertexSample{
                {x, y, z},
                n,
                compute_biome_rgb(ix, iz, n),
                {tx * uv_rep, tz * uv_rep},
                {t.x, t.y, t.z, -1.0f}
            };
        }
    }

    out_indices.reserve(static_cast<usize>(segs) * segs * 6u);
    for (u32 j = 0; j < segs; ++j) {
        for (u32 i = 0; i < segs; ++i) {
            const u32 a = j * grid_ + i;
            const u32 b = a + 1u;
            const u32 c = a + grid_;
            const u32 d = c + 1u;
            out_indices.insert(out_indices.end(), {a, c, d, a, d, b});
        }
    }
}

void TerrainHeightfield::update_mesh_samples(std::vector<TerrainVertexSample>& verts,
                                             const TerrainDirtyRect& dirty) const {
    if (empty() || !dirty.valid || verts.size() != heights_.size()) return;
    const u32 x0 = (dirty.min_x > 1u) ? (dirty.min_x - 1u) : 0u;
    const u32 x1 = std::min(grid_ - 1u, dirty.max_x + 1u);
    const u32 z0 = (dirty.min_z > 1u) ? (dirty.min_z - 1u) : 0u;
    const u32 z1 = std::min(grid_ - 1u, dirty.max_z + 1u);
    const f32 cell = cell_size();

    for (u32 iz = z0; iz <= z1; ++iz) {
        for (u32 ix = x0; ix <= x1; ++ix) {
            const usize idx = static_cast<usize>(iz) * grid_ + ix;
            const math::Vec3 n = compute_grid_normal(ix, iz);
            const u32 xm = (ix > 0) ? (ix - 1) : 0;
            const u32 xp = (ix + 1 < grid_) ? (ix + 1) : (grid_ - 1);
            const f32 dhx = (height_at_index(xp, iz) - height_at_index(xm, iz)) / std::max(1e-4f, static_cast<f32>(xp - xm) * cell);
            const math::Vec3 t = math::normalize(math::Vec3{1.0f, dhx, 0.0f});

            verts[idx].position.y = heights_[idx];
            verts[idx].normal = n;
            verts[idx].biome_rgb = compute_biome_rgb(ix, iz, n);
            verts[idx].tangent = {t.x, t.y, t.z, -1.0f};
        }
    }
}

void TerrainHeightfield::push_undo() {
    if (empty()) return;
    undo_stack_.push_back(Snapshot{grid_, size_, heights_, splat_});
    if (undo_stack_.size() > kMaxUndoSteps) {
        undo_stack_.pop_front();
    }
    redo_stack_.clear();
}

bool TerrainHeightfield::undo() {
    if (undo_stack_.empty()) return false;
    redo_stack_.push_back(Snapshot{grid_, size_, heights_, splat_});
    if (redo_stack_.size() > kMaxUndoSteps) redo_stack_.pop_front();

    Snapshot snap = std::move(undo_stack_.back());
    undo_stack_.pop_back();
    grid_ = snap.grid;
    size_ = snap.size;
    heights_ = std::move(snap.heights);
    splat_ = std::move(snap.splat);
    return true;
}

bool TerrainHeightfield::redo() {
    if (redo_stack_.empty()) return false;
    undo_stack_.push_back(Snapshot{grid_, size_, heights_, splat_});
    if (undo_stack_.size() > kMaxUndoSteps) undo_stack_.pop_front();

    Snapshot snap = std::move(redo_stack_.back());
    redo_stack_.pop_back();
    grid_ = snap.grid;
    size_ = snap.size;
    heights_ = std::move(snap.heights);
    splat_ = std::move(snap.splat);
    return true;
}

void TerrainHeightfield::serialize(std::vector<u8>& out_bytes) const {
    auto write_raw = [&](const void* p, usize n) {
        const auto* b = static_cast<const u8*>(p);
        out_bytes.insert(out_bytes.end(), b, b + n);
    };
    const u32 magic = kTerrainMagic;
    const u32 ver = kTerrainFormatVersion;
    const usize count = heights_.size();
    out_bytes.reserve(out_bytes.size() + 16u + count * 8u);
    write_raw(&magic, 4);
    write_raw(&ver, 4);
    write_raw(&grid_, 4);
    write_raw(&size_, 4);
    if (count > 0) {
        write_raw(heights_.data(), count * sizeof(f32));
        for (const auto& s : splat_) {
            const u8 q[4] = {
                static_cast<u8>(std::clamp(std::lround(s.x * 255.0f), 0L, 255L)),
                static_cast<u8>(std::clamp(std::lround(s.y * 255.0f), 0L, 255L)),
                static_cast<u8>(std::clamp(std::lround(s.z * 255.0f), 0L, 255L)),
                static_cast<u8>(std::clamp(std::lround(s.w * 255.0f), 0L, 255L)),
            };
            write_raw(q, 4);
        }
    }
}

bool TerrainHeightfield::deserialize(std::span<const u8> bytes) {
    usize at = 0;
    auto take = [&](void* out, usize n) -> bool {
        if (at + n > bytes.size()) return false;
        std::memcpy(out, bytes.data() + at, n);
        at += n;
        return true;
    };
    u32 magic = 0, ver = 0, g = 0;
    f32 sz = 0.0f;
    if (!take(&magic, 4) || !take(&ver, 4) || !take(&g, 4) || !take(&sz, 4)) return false;
    if (magic != kTerrainMagic || ver != kTerrainFormatVersion) return false;
    if (g < kMinGrid || g > kMaxGrid || sz < 5.0f || sz > 20000.0f) return false;

    const usize count = static_cast<usize>(g) * g;
    std::vector<f32> h(count);
    std::vector<math::Vec4> s(count);
    if (!take(h.data(), count * sizeof(f32))) return false;
    for (usize i = 0; i < count; ++i) {
        u8 q[4]{};
        if (!take(q, 4)) return false;
        s[i] = {
            static_cast<f32>(q[0]) / 255.0f,
            static_cast<f32>(q[1]) / 255.0f,
            static_cast<f32>(q[2]) / 255.0f,
            static_cast<f32>(q[3]) / 255.0f,
        };
        const f32 sum = s[i].x + s[i].y + s[i].z + s[i].w;
        if (sum > 1e-5f) s[i] = vec4_scale(s[i], 1.0f / sum);
        else s[i] = {1.0f, 0.0f, 0.0f, 0.0f};
    }

    grid_ = g;
    size_ = sz;
    heights_ = std::move(h);
    splat_ = std::move(s);
    undo_stack_.clear();
    redo_stack_.clear();
    return true;
}

const char* TerrainHeightfield::brush_name(TerrainBrushKind k) noexcept {
    switch (k) {
    case TerrainBrushKind::Raise:   return "Raise";
    case TerrainBrushKind::Lower:   return "Lower";
    case TerrainBrushKind::Smooth:  return "Smooth";
    case TerrainBrushKind::Flatten: return "Flatten";
    case TerrainBrushKind::Terrace: return "Terrace";
    case TerrainBrushKind::Noise:   return "Noise";
    case TerrainBrushKind::Erode:   return "Erode";
    case TerrainBrushKind::Paint:   return "Paint";
    case TerrainBrushKind::Ramp:    return "Ramp";
    default:                        return "Raise";
    }
}

const char* TerrainHeightfield::falloff_name(TerrainFalloff f) noexcept {
    switch (f) {
    case TerrainFalloff::Smooth:    return "Smooth";
    case TerrainFalloff::Linear:    return "Linear";
    case TerrainFalloff::Spherical: return "Sphere";
    case TerrainFalloff::Sharp:     return "Sharp";
    case TerrainFalloff::Plateau:   return "Plateau";
    default:                        return "Smooth";
    }
}

const char* TerrainHeightfield::layer_name(TerrainLayer l) noexcept {
    switch (l) {
    case TerrainLayer::Grass: return "Grass";
    case TerrainLayer::Dirt:  return "Dirt";
    case TerrainLayer::Rock:  return "Rock";
    case TerrainLayer::Snow:  return "Snow";
    default:                  return "Grass";
    }
}

const char* TerrainHeightfield::preset_name(TerrainPreset p) noexcept {
    switch (p) {
    case TerrainPreset::Alpine: return "Alpine";
    case TerrainPreset::Hills:  return "Hills";
    case TerrainPreset::Canyon: return "Canyon";
    case TerrainPreset::Island: return "Island";
    case TerrainPreset::Dunes:  return "Dunes";
    case TerrainPreset::Flat:   return "Flat";
    default:                    return "Alpine";
    }
}

} // namespace nova::world
