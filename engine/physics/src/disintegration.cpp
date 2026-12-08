#include "nova/physics/disintegration.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

namespace nova::physics {

namespace {

constexpr f32 kDisTwoPi = 6.28318530718f;

[[nodiscard]] Vec3 rot_q(const Quat& q, const Vec3& v) noexcept {
    // q = (x, y, z, w)
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = math::cross(u, v) * 2.0f;
    return v + t * q.w + math::cross(u, t);
}

[[nodiscard]] Vec3 inv_rot_q(const Quat& q, const Vec3& v) noexcept {
    const Quat qi{-q.x, -q.y, -q.z, q.w};
    return rot_q(qi, v);
}

[[nodiscard]] Quat quat_mul(const Quat& a, const Quat& b) noexcept {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

[[nodiscard]] Quat quat_axis_angle(const Vec3& axis, f32 rad) noexcept {
    const f32 h = 0.5f * rad;
    const f32 s = std::sin(h);
    return math::normalize(Quat{axis.x * s, axis.y * s, axis.z * s, std::cos(h)});
}

// Bold 5x7 block-font bitmap (uppercase A-Z, 0-9, space) for crisp architectural 3D logo packing!
struct Glyph5x7 {
    char ch;
    std::array<u8, 7> rows; // 5 LSBs per row, top to bottom
};

constexpr std::array<Glyph5x7, 37> kFont5x7{{
    {'A', {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
    {'B', {0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110}},
    {'C', {0b01111, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b01111}},
    {'D', {0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110}},
    {'E', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111}},
    {'F', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000}},
    {'G', {0b01111, 0b10000, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111}},
    {'H', {0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
    {'I', {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b11111}},
    {'J', {0b00111, 0b00010, 0b00010, 0b00010, 0b10010, 0b10010, 0b01100}},
    {'K', {0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001}},
    {'L', {0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111}},
    {'M', {0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001}},
    {'N', {0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001, 0b10001}},
    {'O', {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
    {'P', {0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000}},
    {'Q', {0b01110, 0b10001, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101}},
    {'R', {0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001}},
    {'S', {0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110}},
    {'T', {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100}},
    {'U', {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
    {'V', {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100}},
    {'W', {0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b11011, 0b10001}},
    {'X', {0b10001, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b10001}},
    {'Y', {0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100}},
    {'Z', {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111}},
    {'0', {0b01110, 0b10011, 0b10101, 0b10101, 0b11001, 0b10001, 0b01110}},
    {'1', {0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110}},
    {'2', {0b01110, 0b10001, 0b00001, 0b00110, 0b01000, 0b10000, 0b11111}},
    {'3', {0b11110, 0b00001, 0b00001, 0b01110, 0b00001, 0b00001, 0b11110}},
    {'4', {0b10001, 0b10001, 0b10001, 0b11111, 0b00001, 0b00001, 0b00001}},
    {'5', {0b11111, 0b10000, 0b10000, 0b11110, 0b00001, 0b00001, 0b11110}},
    {'6', {0b01111, 0b10000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110}},
    {'7', {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000}},
    {'8', {0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110}},
    {'9', {0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00001, 0b11110}},
    {' ', {0, 0, 0, 0, 0, 0, 0}},
}};

const Glyph5x7& lookup_glyph(char raw) noexcept {
    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    for (const auto& g : kFont5x7) {
        if (g.ch == up) return g;
    }
    return kFont5x7.back();
}

} // namespace

DisintegrationSystem::DisintegrationSystem(const DisintegrationConfig& cfg) noexcept : cfg_(cfg) {
    rng_state_ = 0x51A7F00D12345678ull ^ (static_cast<u64>(cfg_.seed) * 0x9E3779B97F4A7C15ull);
    rng_inc_   = ((static_cast<u64>(cfg_.seed) << 1u) | 1ull) ^ 0xDA3E39CB94B95BDBull;
}

u32 DisintegrationSystem::next_u32() noexcept {
    const u64 old = rng_state_;
    rng_state_ = old * 6364136223846793005ull + rng_inc_;
    const u32 xs = static_cast<u32>(((old >> 18u) ^ old) >> 27u);
    const u32 r = static_cast<u32>(old >> 59u);
    return (xs >> r) | (xs << ((0u - r) & 31u));
}

f32 DisintegrationSystem::next_f01() noexcept {
    return static_cast<f32>(next_u32() >> 8u) * (1.0f / 16777216.0f);
}

f32 DisintegrationSystem::next_signed() noexcept {
    return next_f01() * 2.0f - 1.0f;
}

void DisintegrationSystem::build_from_text(std::string_view text, f32 letter_height, f32 depth) {
    grains_.clear();
    mist_spawns_.clear();
    rng_state_ = 0x51A7F00D12345678ull ^ (static_cast<u64>(cfg_.seed) * 0x9E3779B97F4A7C15ull);
    rng_inc_   = ((static_cast<u64>(cfg_.seed) << 1u) | 1ull) ^ 0xDA3E39CB94B95BDBull;

    std::string clean;
    for (char c : text) {
        if (clean.size() >= 12u) break;
        if (std::isalnum(static_cast<unsigned char>(c)) || c == ' ') clean.push_back(c);
    }
    if (clean.empty()) clean = "NOVA";

    const f32 lh = std::clamp(letter_height, 0.4f, 6.0f);
    const f32 dp = std::clamp(depth, 0.08f, 1.5f);
    const f32 cell = lh / 7.0f;
    const f32 char_adv = cell * 6.2f;
    const f32 total_w = static_cast<f32>(clean.size()) * char_adv - cell * 1.2f;
    const f32 x0 = -total_w * 0.5f;

    // Collect filled 2D glyph cells first so we can distribute `target_grains` densely & evenly!
    struct CellPos { f32 cx; f32 cy; };
    std::vector<CellPos> filled;
    filled.reserve(clean.size() * 22u);
    for (usize ci = 0; ci < clean.size(); ++ci) {
        const auto& gl = lookup_glyph(clean[ci]);
        const f32 bx = x0 + static_cast<f32>(ci) * char_adv;
        for (int row = 0; row < 7; ++row) {
            const u8 bits = gl.rows[static_cast<usize>(row)];
            for (int col = 0; col < 5; ++col) {
                if ((bits >> (4 - col)) & 1u) {
                    const f32 px = bx + (static_cast<f32>(col) + 0.5f) * cell;
                    const f32 py = (static_cast<f32>(6 - row) + 0.5f) * cell;
                    filled.push_back({px, py});
                }
            }
        }
    }
    if (filled.empty()) return;

    const u32 target = std::clamp(cfg_.target_grains, 400u, 45000u);
    const u32 per_cell = std::max(1u, (target + static_cast<u32>(filled.size()) - 1u) / static_cast<u32>(filled.size()));
    grains_.reserve(std::min<usize>(static_cast<usize>(target) + 64u, 45000u));

    bmin_ = { 1e9f,  1e9f,  1e9f};
    bmax_ = {-1e9f, -1e9f, -1e9f};
    for (const auto& fc : filled) {
        for (u32 k = 0; k < per_cell && grains_.size() < target; ++k) {
            const f32 jx = next_signed() * (cell * 0.47f);
            const f32 jy = next_signed() * (cell * 0.47f);
            // 55% outer shell (front/back faces) for crisp sharp letters, 45% interior volume!
            f32 jz = next_signed() * (dp * 0.48f);
            const f32 shell_roll = next_f01();
            if (shell_roll < 0.28f) jz = (0.42f + 0.08f * next_f01()) * dp;
            else if (shell_roll < 0.56f) jz = -(0.42f + 0.08f * next_f01()) * dp;
            const Vec3 lp{fc.cx + jx, fc.cy + jy, jz};

            DisintegrationGrain g{};
            g.rest_local = lp;
            g.position = lp;
            g.base_scale = cfg_.grain_size * (0.68f + 0.64f * next_f01());
            g.cur_scale = g.base_scale;
            const f32 z_surf = std::clamp(std::abs(jz) / std::max(dp * 0.5f, 1e-3f), 0.0f, 1.0f);
            const f32 y_norm = std::clamp(lp.y / std::max(lh, 0.2f), 0.0f, 1.0f);
            g.ao = std::clamp(0.66f + 0.22f * z_surf + 0.14f * y_norm, 0.58f, 1.0f);
            // Smooth multi-frequency spatial noise makes the disintegration edge jagged & organic like real sand/ice!
            const f32 n_spatial = 0.52f * std::sin(lp.y * 4.7f + lp.x * 2.3f) +
                                  0.28f * std::cos(lp.z * 9.5f - lp.y * 7.8f) +
                                  0.32f * next_signed();
            g.noise_offset = n_spatial;
            Vec3 ax{next_signed(), next_signed(), next_signed()};
            if (math::length(ax) < 1e-4f) ax = {0.0f, 1.0f, 0.0f};
            g.spin_axis = math::normalize(ax);
            g.spin_rate = cfg_.spin_speed * (0.4f + 0.9f * next_f01());
            g.seed_hash = next_u32();
            g.rotation = quat_axis_angle(g.spin_axis, next_f01() * kDisTwoPi);
            grains_.push_back(g);

            bmin_.x = std::min(bmin_.x, lp.x); bmin_.y = std::min(bmin_.y, lp.y); bmin_.z = std::min(bmin_.z, lp.z);
            bmax_.x = std::max(bmax_.x, lp.x); bmax_.y = std::max(bmax_.y, lp.y); bmax_.z = std::max(bmax_.z, lp.z);
        }
    }
    ++topology_version_;
    ++visual_version_;
    stats_ = {static_cast<u32>(grains_.size()), static_cast<u32>(grains_.size()), 0u, 0u};
}

void DisintegrationSystem::build_from_mask(const u8* mask, u32 width, u32 height, f32 letter_height, f32 depth) {
    grains_.clear();
    mist_spawns_.clear();
    if (!mask || width < 4u || height < 4u) return;

    rng_state_ = 0x51A7F00D12345678ull ^ (static_cast<u64>(cfg_.seed) * 0x9E3779B97F4A7C15ull);
    rng_inc_   = ((static_cast<u64>(cfg_.seed) << 1u) | 1ull) ^ 0xDA3E39CB94B95BDBull;

    // 1. Find tight bounding box of filled pixels & classify razor-sharp boundary vs interior pixels
    u32 min_x = width, max_x = 0u, min_y = height, max_y = 0u;
    struct MaskPix { u16 x; u16 y; u8 edge; };
    std::vector<MaskPix> edge_pix;
    std::vector<MaskPix> inner_pix;
    edge_pix.reserve(static_cast<usize>(width) * height / 10u);
    inner_pix.reserve(static_cast<usize>(width) * height / 4u);

    auto alpha_at = [&](i32 x, i32 y) noexcept -> u8 {
        if (x < 0 || y < 0 || x >= static_cast<i32>(width) || y >= static_cast<i32>(height)) return 0u;
        return mask[static_cast<usize>(y) * width + static_cast<usize>(x)];
    };

    for (u32 y = 0u; y < height; ++y) {
        for (u32 x = 0u; x < width; ++x) {
            if (mask[static_cast<usize>(y) * width + x] < 96u) continue;
            min_x = std::min(min_x, x); max_x = std::max(max_x, x);
            min_y = std::min(min_y, y); max_y = std::max(max_y, y);
            const i32 ix = static_cast<i32>(x);
            const i32 iy = static_cast<i32>(y);
            const bool is_edge =
                alpha_at(ix - 1, iy) < 96u || alpha_at(ix + 1, iy) < 96u ||
                alpha_at(ix, iy - 1) < 96u || alpha_at(ix, iy + 1) < 96u ||
                alpha_at(ix - 2, iy) < 96u || alpha_at(ix + 2, iy) < 96u ||
                alpha_at(ix, iy - 2) < 96u || alpha_at(ix, iy + 2) < 96u;
            if (is_edge) edge_pix.push_back({static_cast<u16>(x), static_cast<u16>(y), 1u});
            else         inner_pix.push_back({static_cast<u16>(x), static_cast<u16>(y), 0u});
        }
    }
    if (edge_pix.empty() && inner_pix.empty()) return;

    const f32 lh = std::clamp(letter_height, 0.4f, 6.0f);
    const f32 dp = std::clamp(depth, 0.08f, 1.5f);
    const f32 span_y = static_cast<f32>(std::max(1u, max_y - min_y + 1u));
    const f32 span_x = static_cast<f32>(std::max(1u, max_x - min_x + 1u));
    const f32 px_scale = lh / span_y;
    const f32 cx_px = 0.5f * static_cast<f32>(min_x + max_x);
    const f32 base_y_px = static_cast<f32>(max_y);

    const u32 target = std::clamp(cfg_.target_grains, 400u, 45000u);
    grains_.reserve(target);
    bmin_ = { 1e9f,  1e9f,  1e9f};
    bmax_ = {-1e9f, -1e9f, -1e9f};

    // Pack 30% onto crisp side-walls (edge pixels across full depth), 42% on front/back faces, 28% inside volume!
    // This makes letters look like razor-sharp sculpted 3D sand monoliths that crumble realistically from inside out!
    const f32 z_half = std::max(0.02f, dp * 0.5f - cfg_.grain_size * 0.25f);
    const usize total_pix = edge_pix.size() + inner_pix.size();

    for (u32 k = 0u; k < target; ++k) {
        const f32 mode = next_f01();
        MaskPix mp{};
        f32 lz = 0.0f;
        f32 surf_ao = 0.85f;
        if (mode < 0.30f && !edge_pix.empty()) {
            // Crisp extruded side wall along glyph contour!
            mp = edge_pix[next_u32() % static_cast<u32>(edge_pix.size())];
            lz = next_signed() * z_half;
            surf_ao = 0.86f + 0.14f * (std::abs(lz) / std::max(z_half, 1e-3f));
        } else {
            const u32 ridx = next_u32() % static_cast<u32>(total_pix);
            mp = (ridx < edge_pix.size()) ? edge_pix[ridx] : inner_pix[ridx - edge_pix.size()];
            if (mode < 0.72f) {
                // Crisp front / back face crust (slight 2mm natural micro-roughness!)
                const f32 side = (next_f01() < 0.55f) ? 1.0f : -1.0f;
                lz = side * z_half * (0.86f + 0.14f * next_f01());
                surf_ao = 0.84f + 0.16f * (mp.edge ? 1.0f : 0.72f);
            } else {
                // Packed interior volume sand
                lz = next_signed() * z_half * 0.84f;
                surf_ao = 0.62f + 0.18f * (std::abs(lz) / std::max(z_half, 1e-3f));
            }
        }

        const f32 lx = (static_cast<f32>(mp.x) - cx_px + next_signed() * 0.42f) * px_scale;
        const f32 ly = (base_y_px - static_cast<f32>(mp.y) + next_signed() * 0.42f) * px_scale;
        const Vec3 lp{lx, ly, lz};

        DisintegrationGrain g{};
        g.rest_local = lp;
        g.position = lp;
        // Natural sand grain size distribution: mostly fine grains with occasional tiny pebbles & micro-silt!
        const f32 sz_r = next_f01();
        g.base_scale = cfg_.grain_size * (0.58f + 0.82f * sz_r * sz_r + 0.20f * next_f01());
        g.cur_scale = g.base_scale;
        const f32 y_norm = std::clamp(ly / std::max(lh, 0.2f), 0.0f, 1.0f);
        g.ao = std::clamp(surf_ao * (0.82f + 0.18f * y_norm), 0.54f, 1.0f);
        // Organic ragged sand-erosion wave (erodes slightly faster at top/edges like real wind-blown sand!)
        g.noise_offset = 0.48f * std::sin(lp.y * 5.1f + lp.x * 2.4f) +
                         0.26f * std::cos(lp.z * 11.0f - lp.y * 8.3f) +
                         0.22f * (y_norm - 0.5f) +
                         0.28f * next_signed();
        Vec3 ax{next_signed(), next_signed(), next_signed()};
        if (math::length(ax) < 1e-4f) ax = {0.0f, 1.0f, 0.0f};
        g.spin_axis = math::normalize(ax);
        g.spin_rate = cfg_.spin_speed * (0.35f + 0.95f * next_f01());
        g.seed_hash = next_u32();
        g.rotation = quat_axis_angle(g.spin_axis, next_f01() * kDisTwoPi);
        grains_.push_back(g);

        bmin_.x = std::min(bmin_.x, lp.x); bmin_.y = std::min(bmin_.y, lp.y); bmin_.z = std::min(bmin_.z, lp.z);
        bmax_.x = std::max(bmax_.x, lp.x); bmax_.y = std::max(bmax_.y, lp.y); bmax_.z = std::max(bmax_.z, lp.z);
    }
    (void)span_x;
    ++topology_version_;
    ++visual_version_;
    stats_ = {static_cast<u32>(grains_.size()), static_cast<u32>(grains_.size()), 0u, 0u};
}

void DisintegrationSystem::build_from_triangles(const std::vector<Vec3>& positions, const std::vector<u32>& indices,
                                                const Vec3& mesh_scale) {
    grains_.clear();
    mist_spawns_.clear();
    rng_state_ = 0x51A7F00D12345678ull ^ (static_cast<u64>(cfg_.seed) * 0x9E3779B97F4A7C15ull);
    rng_inc_   = ((static_cast<u64>(cfg_.seed) << 1u) | 1ull) ^ 0xDA3E39CB94B95BDBull;

    const usize ntris = indices.size() / 3u;
    if (ntris == 0u || positions.empty()) return;

    // Area-weighted CDF across all triangles so large & small triangles get uniform crystal density!
    std::vector<f32> cdf;
    cdf.reserve(ntris);
    f32 total_area = 0.0f;
    for (usize t = 0; t < ntris; ++t) {
        const u32 i0 = indices[t * 3u + 0u];
        const u32 i1 = indices[t * 3u + 1u];
        const u32 i2 = indices[t * 3u + 2u];
        f32 area = 0.0f;
        if (i0 < positions.size() && i1 < positions.size() && i2 < positions.size()) {
            const Vec3 p0{positions[i0].x * mesh_scale.x, positions[i0].y * mesh_scale.y, positions[i0].z * mesh_scale.z};
            const Vec3 p1{positions[i1].x * mesh_scale.x, positions[i1].y * mesh_scale.y, positions[i1].z * mesh_scale.z};
            const Vec3 p2{positions[i2].x * mesh_scale.x, positions[i2].y * mesh_scale.y, positions[i2].z * mesh_scale.z};
            area = 0.5f * math::length(math::cross(p1 - p0, p2 - p0));
        }
        total_area += std::max(area, 1e-6f);
        cdf.push_back(total_area);
    }
    if (total_area <= 1e-6f) return;

    const u32 target = std::clamp(cfg_.target_grains, 400u, 45000u);
    // Auto-fit grain size to the mesh's exact surface area so large Cars/Jets look 100% SOLID with zero see-through holes!
    const f32 ideal_grain_sz = std::clamp(std::sqrt(total_area / static_cast<f32>(target)) * 0.92f, 0.011f, 0.068f);
    cfg_.grain_size = ideal_grain_sz;
    grains_.reserve(target);
    bmin_ = { 1e9f,  1e9f,  1e9f};
    bmax_ = {-1e9f, -1e9f, -1e9f};

    for (u32 k = 0; k < target; ++k) {
        const f32 pick = next_f01() * total_area;
        const auto it = std::lower_bound(cdf.begin(), cdf.end(), pick);
        const usize ti = std::min<usize>(static_cast<usize>(it - cdf.begin()), ntris - 1u);
        const u32 i0 = indices[ti * 3u + 0u];
        const u32 i1 = indices[ti * 3u + 1u];
        const u32 i2 = indices[ti * 3u + 2u];
        if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size()) continue;

        const Vec3 p0{positions[i0].x * mesh_scale.x, positions[i0].y * mesh_scale.y, positions[i0].z * mesh_scale.z};
        const Vec3 p1{positions[i1].x * mesh_scale.x, positions[i1].y * mesh_scale.y, positions[i1].z * mesh_scale.z};
        const Vec3 p2{positions[i2].x * mesh_scale.x, positions[i2].y * mesh_scale.y, positions[i2].z * mesh_scale.z};
        // Uniform barycentric sampling flush on triangle surface (minimal inset so shell stays crisp & opaque!)
        const f32 r1 = std::sqrt(next_f01());
        const f32 r2 = next_f01();
        Vec3 tn = math::cross(p1 - p0, p2 - p0);
        const f32 tnl = math::length(tn);
        tn = (tnl > 1e-6f) ? (tn * (1.0f / tnl)) : Vec3{0.0f, 1.0f, 0.0f};
        const f32 inset = next_f01() * cfg_.grain_size * 0.45f;
        const Vec3 lp = p0 * (1.0f - r1) + p1 * (r1 * (1.0f - r2)) + p2 * (r1 * r2) - tn * inset;

        DisintegrationGrain g{};
        g.rest_local = lp;
        g.position = lp;
        const f32 sz_r = next_f01();
        g.base_scale = cfg_.grain_size * (0.76f + 0.52f * sz_r * sz_r + 0.16f * next_f01());
        g.cur_scale = g.base_scale;
        // Bright natural surface shading (avoids dark inverted-normal artifacts on imported GLB meshes!)
        g.ao = std::clamp(0.80f + 0.20f * std::abs(tn.y), 0.76f, 1.0f);
        g.noise_offset = 0.55f * std::sin(lp.y * 4.1f + lp.x * 2.3f + lp.z * 2.7f) + 0.35f * next_signed();
        Vec3 ax{next_signed(), next_signed(), next_signed()};
        if (math::length(ax) < 1e-4f) ax = {0.0f, 1.0f, 0.0f};
        g.spin_axis = math::normalize(ax);
        g.spin_rate = cfg_.spin_speed * (0.4f + 0.9f * next_f01());
        g.seed_hash = next_u32();
        g.rotation = quat_axis_angle(g.spin_axis, next_f01() * kDisTwoPi);
        grains_.push_back(g);

        bmin_.x = std::min(bmin_.x, lp.x); bmin_.y = std::min(bmin_.y, lp.y); bmin_.z = std::min(bmin_.z, lp.z);
        bmax_.x = std::max(bmax_.x, lp.x); bmax_.y = std::max(bmax_.y, lp.y); bmax_.z = std::max(bmax_.z, lp.z);
    }
    // Auto-select best sweep axis: Top-Down Y for tall Characters, Front-to-Back Z or X along longest horizontal axis for Cars/Jets!
    const f32 ex = bmax_.x - bmin_.x;
    const f32 ey = bmax_.y - bmin_.y;
    const f32 ez = bmax_.z - bmin_.z;
    if (ey > std::max(ex, ez) * 1.25f) {
        cfg_.sweep_axis = 2u; // Tall character -> sweep Top-Down (head to feet)!
        cfg_.sweep_left_to_right = false;
    } else if (ez > ex * 1.10f) {
        cfg_.sweep_axis = 1u; // Long Car/Jet along Z -> sweep Front-to-Back!
    } else {
        cfg_.sweep_axis = 0u;
    }
    ++topology_version_;
    ++visual_version_;
    stats_ = {static_cast<u32>(grains_.size()), static_cast<u32>(grains_.size()), 0u, 0u};
}

void DisintegrationSystem::rescale_grains(f32 new_grain_size) noexcept {
    const f32 old_sz = std::max(cfg_.grain_size, 0.002f);
    const f32 clamped = std::clamp(new_grain_size, 0.004f, 0.14f);
    const f32 ratio = clamped / old_sz;
    cfg_.grain_size = clamped;
    if (std::abs(ratio - 1.0f) < 1e-4f) return;
    for (auto& g : grains_) {
        g.base_scale *= ratio;
        g.cur_scale *= ratio;
    }
    ++visual_version_;
}

void DisintegrationSystem::clear_pile_grid(const Vec3& origin) noexcept {
    pile_origin_ = origin;
    if (pile_grid_.size() != static_cast<usize>(kPileGridRes) * kPileGridRes) {
        pile_grid_.assign(static_cast<usize>(kPileGridRes) * kPileGridRes, 0.0f);
    } else {
        std::fill(pile_grid_.begin(), pile_grid_.end(), 0.0f);
    }
}

void DisintegrationSystem::compute_effector_box(const Vec3& origin, const Quat& orientation, const Vec3& scale,
                                                Vec3& out_center, Vec3& out_half_extents) const noexcept {
    const f32 pad = std::max(0.28f, cfg_.effector_width * 0.55f);
    const f32 u = std::clamp(cfg_.sweep_progress, 0.0f, 1.0f);
    f32 lx = 0.5f * (bmin_.x + bmax_.x);
    f32 ly = 0.5f * (bmin_.y + bmax_.y);
    f32 lz = 0.5f * (bmin_.z + bmax_.z);
    Vec3 he{
        std::max(0.30f, 0.55f * (bmax_.x - bmin_.x + 0.45f) * std::abs(scale.x)),
        std::max(0.30f, 0.55f * (bmax_.y - bmin_.y + 0.45f) * std::abs(scale.y)),
        std::max(0.30f, 0.55f * (bmax_.z - bmin_.z + 0.45f) * std::abs(scale.z)),
    };
    if (cfg_.sweep_axis == 1u) {
        const f32 s0 = cfg_.sweep_left_to_right ? (bmin_.z - pad) : (bmax_.z + pad);
        const f32 s1 = cfg_.sweep_left_to_right ? (bmax_.z + pad) : (bmin_.z - pad);
        lz = s0 + (s1 - s0) * u;
        he.z = std::max(0.25f, cfg_.effector_width * std::abs(scale.z));
    } else if (cfg_.sweep_axis == 2u) {
        const f32 s0 = cfg_.sweep_left_to_right ? (bmin_.y - pad) : (bmax_.y + pad);
        const f32 s1 = cfg_.sweep_left_to_right ? (bmax_.y + pad) : (bmin_.y - pad);
        ly = s0 + (s1 - s0) * u;
        he.y = std::max(0.22f, cfg_.effector_width * 0.65f * std::abs(scale.y));
    } else {
        const f32 s0 = cfg_.sweep_left_to_right ? (bmin_.x - pad) : (bmax_.x + pad);
        const f32 s1 = cfg_.sweep_left_to_right ? (bmax_.x + pad) : (bmin_.x - pad);
        lx = s0 + (s1 - s0) * u;
        he.x = std::max(0.25f, cfg_.effector_width * std::abs(scale.x));
    }
    const Vec3 scaled_local{lx * scale.x, ly * scale.y, lz * scale.z};
    out_center = origin + rot_q(orientation, scaled_local);
    out_half_extents = he;
}

math::Vec4 DisintegrationSystem::compute_dissolve_plane(const Vec3& origin, const Quat& orientation, const Vec3& scale) const noexcept {
    // Extra margin >= edge_noise so at sweep_progress == 0.0 the ENTIRE original object is 100% solid & untouched,
    // and at sweep_progress == 1.0 the ENTIRE original object is 100% dissolved!
    const f32 pad = std::max(0.32f, cfg_.edge_noise * 1.15f + 0.15f);
    const f32 u = std::clamp(cfg_.sweep_progress, 0.0f, 1.0f);
    const f32 ax_min = (cfg_.sweep_axis == 1u) ? bmin_.z : (cfg_.sweep_axis == 2u ? bmin_.y : bmin_.x);
    const f32 ax_max = (cfg_.sweep_axis == 1u) ? bmax_.z : (cfg_.sweep_axis == 2u ? bmax_.y : bmax_.x);
    const f32 s_start = cfg_.sweep_left_to_right ? (ax_min - pad) : (ax_max + pad);
    const f32 s_end   = cfg_.sweep_left_to_right ? (ax_max + pad) : (ax_min - pad);
    const f32 s_cur   = s_start + (s_end - s_start) * u;

    Vec3 local_pt{0.5f * (bmin_.x + bmax_.x), 0.5f * (bmin_.y + bmax_.y), 0.5f * (bmin_.z + bmax_.z)};
    Vec3 local_n{0.0f, 0.0f, 0.0f};
    if (cfg_.sweep_axis == 1u) {
        local_pt.z = s_cur;
        local_n = {0.0f, 0.0f, cfg_.sweep_left_to_right ? -1.0f : 1.0f};
    } else if (cfg_.sweep_axis == 2u) {
        local_pt.y = s_cur;
        local_n = {0.0f, cfg_.sweep_left_to_right ? -1.0f : 1.0f, 0.0f};
    } else {
        local_pt.x = s_cur;
        local_n = {cfg_.sweep_left_to_right ? -1.0f : 1.0f, 0.0f, 0.0f};
    }
    const Vec3 wp = origin + rot_q(orientation, {local_pt.x * scale.x, local_pt.y * scale.y, local_pt.z * scale.z});
    const Vec3 wn = math::normalize(rot_q(orientation, local_n));
    return {wn.x, wn.y, wn.z, math::dot(wp, wn)};
}

void DisintegrationSystem::finalize_grains(const Vec3& origin, const Quat& orientation, const Vec3& scale) noexcept {
    clear_pile_grid(origin);
    for (auto& g : grains_) {
        const Vec3 lp{g.rest_local.x * scale.x, g.rest_local.y * scale.y, g.rest_local.z * scale.z};
        g.position = origin + rot_q(orientation, lp);
        g.velocity = {0.0f, 0.0f, 0.0f};
        g.cur_scale = g.base_scale * std::max({std::abs(scale.x), std::abs(scale.y), std::abs(scale.z), 0.1f});
        g.age = 0.0f;
        g.speed_norm = 0.0f;
        g.freed = false;
        g.settled = false;
        g.dead = false;
    }
    ++visual_version_;
    stats_ = {static_cast<u32>(grains_.size()), static_cast<u32>(grains_.size()), 0u, 0u};
}

void DisintegrationSystem::reset_solid(const Vec3& origin, const Quat& orientation, const Vec3& scale) noexcept {
    cfg_.sweep_progress = 0.0f;
    cfg_.reverse_reassemble = false;
    sim_time_ = 0.0f;
    mist_spawns_.clear();
    finalize_grains(origin, orientation, scale);
}

void DisintegrationSystem::trigger_sweep(const Vec3& origin, const Quat& orientation, const Vec3& scale) noexcept {
    reset_solid(origin, orientation, scale);
    cfg_.playing = true;
    cfg_.auto_sweep = true;
}

bool DisintegrationSystem::step(f32 dt, const Vec3& origin, const Quat& orientation, const Vec3& scale,
                                bool use_manual_effector, const Vec3& manual_effector_world) noexcept {
    mist_spawns_.clear();
    if (grains_.empty()) return false;
    const f32 safe_dt = std::clamp(dt, 0.0f, 0.05f);
    const f32 sc_mag = std::max({std::abs(scale.x), std::abs(scale.y), std::abs(scale.z), 0.1f});

    // Advance auto-sweep progress (and sweep BACKWARDS smoothly during Reverse Reassemble so the real original mesh re-materializes!)
    if (cfg_.playing) {
        if (cfg_.reverse_reassemble) {
            cfg_.sweep_progress = std::max(0.0f, cfg_.sweep_progress - std::max(0.05f, cfg_.sweep_speed * 1.4f) * safe_dt);
        } else if (cfg_.auto_sweep) {
            cfg_.sweep_progress = std::min(1.0f, cfg_.sweep_progress + std::max(0.01f, cfg_.sweep_speed) * safe_dt);
        }
    }

    // Compute sweeping front along selected axis (0=X, 1=Z Front<->Back, 2=Y Top->Down!)
    const f32 pad = std::max(0.28f, cfg_.effector_width * 0.55f);
    const f32 ax_min = (cfg_.sweep_axis == 1u) ? bmin_.z : (cfg_.sweep_axis == 2u ? bmin_.y : bmin_.x);
    const f32 ax_max = (cfg_.sweep_axis == 1u) ? bmax_.z : (cfg_.sweep_axis == 2u ? bmax_.y : bmax_.x);
    const f32 s_start = cfg_.sweep_left_to_right ? (ax_min - pad) : (ax_max + pad);
    const f32 s_end   = cfg_.sweep_left_to_right ? (ax_max + pad) : (ax_min - pad);
    const f32 sweep_pos = s_start + (s_end - s_start) * std::clamp(cfg_.sweep_progress, 0.0f, 1.0f);
    const math::Vec4 world_dis_plane = compute_dissolve_plane(origin, orientation, scale);

    Vec3 man_local{};
    if (use_manual_effector) {
        man_local = inv_rot_q(orientation, manual_effector_world - origin);
        man_local.x /= (std::abs(scale.x) > 1e-4f ? scale.x : 1.0f);
        man_local.y /= (std::abs(scale.y) > 1e-4f ? scale.y : 1.0f);
        man_local.z /= (std::abs(scale.z) > 1e-4f ? scale.z : 1.0f);
    }

    const Vec3 wdir = (math::length(cfg_.wind_dir) > 1e-4f) ? math::normalize(cfg_.wind_dir) : Vec3{1.0f, 0.12f, 0.0f};
    const f32 w_str = cfg_.wind_strength;
    const f32 c_str = cfg_.curl_strength;
    const f32 c_frq = std::max(0.05f, cfg_.curl_freq);
    const f32 drag_k = std::exp(-std::clamp(cfg_.drag, 0.0f, 5.0f) * safe_dt);

    if (cfg_.playing) sim_time_ += safe_dt;
    const f32 t = sim_time_;

    if (cfg_.granular_pileup && pile_grid_.size() != static_cast<usize>(kPileGridRes) * kPileGridRes) {
        clear_pile_grid(origin);
    }
    if (cfg_.reverse_reassemble && !pile_grid_.empty()) {
        std::fill(pile_grid_.begin(), pile_grid_.end(), 0.0f);
    }

    const f32 pile_half = 0.5f * static_cast<f32>(kPileGridRes) * kPileCellSize;
    const f32 inv_cell = 1.0f / kPileCellSize;
    const f32 max_repose_dh = kPileCellSize * std::clamp(cfg_.sand_repose_slope, 0.20f, 1.35f);
    auto pile_idx = [&](f32 wx, f32 wz, i32& out_gx, i32& out_gz) noexcept -> bool {
        out_gx = static_cast<i32>(std::floor((wx - (pile_origin_.x - pile_half)) * inv_cell));
        out_gz = static_cast<i32>(std::floor((wz - (pile_origin_.z - pile_half)) * inv_cell));
        return out_gx >= 1 && out_gz >= 1 &&
               out_gx < static_cast<i32>(kPileGridRes) - 1 &&
               out_gz < static_cast<i32>(kPileGridRes) - 1;
    };

    u32 n_frozen = 0u, n_freed = 0u, n_dead = 0u;
    bool any_moved = false;

    for (auto& g : grains_) {
        const Vec3 rest_world = origin + rot_q(orientation, {g.rest_local.x * scale.x, g.rest_local.y * scale.y, g.rest_local.z * scale.z});

        if (cfg_.reverse_reassemble && cfg_.playing) {
            if (!g.freed) {
                g.position = rest_world;
                g.cur_scale = g.base_scale * sc_mag;
                g.speed_norm = 0.0f;
                ++n_frozen;
                continue;
            }
            g.dead = false;
            g.settled = false;
            const Vec3 to_rest = rest_world - g.position;
            const f32 d = math::length(to_rest);
            if (d < 0.045f) {
                g.position = rest_world;
                g.velocity = {0.0f, 0.0f, 0.0f};
                g.freed = false;
                g.settled = false;
                g.age = 0.0f;
                g.speed_norm = 0.0f;
                g.cur_scale = g.base_scale * sc_mag;
                ++n_frozen;
                any_moved = true;
                continue;
            }
            // Swirling magical reassembly back into the crisp 3D letters!
            const Vec3 dir = to_rest * (1.0f / d);
            const Vec3 swirl = math::cross({0.0f, 1.0f, 0.0f}, dir) * std::min(2.2f, d * 0.65f);
            g.velocity = g.velocity * 0.84f + (dir * (7.5f + d * 3.8f) + swirl) * 0.16f;
            g.position = g.position + g.velocity * safe_dt;
            g.cur_scale = g.base_scale * sc_mag * std::clamp(1.0f - d * 0.06f, 0.35f, 1.0f);
            g.speed_norm = std::clamp(math::length(g.velocity) / 10.0f, 0.0f, 1.0f);
            ++n_freed;
            any_moved = true;
            continue;
        }

        if (!g.freed) {
            g.position = rest_world;
            g.cur_scale = g.base_scale * sc_mag;
            g.speed_norm = 0.0f;

            // Check if the sweeping Effector Box has reached this grain (with organic ragged erosion noise!)
            bool trigger = false;
            if (cfg_.playing) {
                if (use_manual_effector) {
                    const f32 ew = std::max(0.25f, cfg_.effector_width);
                    if (std::abs(g.rest_local.x - man_local.x) <= ew &&
                        std::abs(g.rest_local.y - man_local.y) <= ew * 1.4f &&
                        std::abs(g.rest_local.z - man_local.z) <= ew * 1.4f) {
                        trigger = true;
                    }
                } else if (cfg_.live_original_dissolve) {
                    // BIT-IDENTICAL to GPU shader nova_dissolve_dist(wp) -> sand grains burst out AT THE EXACT MILLIMETER the original mesh erodes!
                    const f32 wn = 0.48f * std::sin(rest_world.y * 4.7f + rest_world.x * 2.3f + rest_world.z * 2.7f)
                                 + 0.28f * std::cos(rest_world.z * 9.5f - rest_world.y * 7.8f + rest_world.x * 5.1f)
                                 + 0.16f * std::sin(rest_world.x * 15.3f - rest_world.y * 12.1f + rest_world.z * 13.7f);
                    const f32 d_dis = rest_world.x * world_dis_plane.x + rest_world.y * world_dis_plane.y +
                                      rest_world.z * world_dis_plane.z - world_dis_plane.w + wn * cfg_.edge_noise;
                    trigger = (d_dis > 0.0f);
                } else if (cfg_.sweep_progress > 0.001f) {
                    const f32 coord = (cfg_.sweep_axis == 1u) ? g.rest_local.z : (cfg_.sweep_axis == 2u ? g.rest_local.y : g.rest_local.x);
                    const f32 g_ax = coord + g.noise_offset * cfg_.edge_noise;
                    trigger = cfg_.sweep_left_to_right ? (g_ax <= sweep_pos) : (g_ax >= sweep_pos);
                }
            }
            if (trigger) {
                g.freed = true;
                g.settled = false;
                g.age = 0.0f;
                // Crisp initial release impulse: heavy sand drops & drifts, light dust gusts away!
                const f32 h0 = static_cast<f32>(g.seed_hash & 255u) / 255.0f;
                const f32 h1 = static_cast<f32>((g.seed_hash >> 8u) & 255u) / 255.0f;
                const f32 h2 = static_cast<f32>((g.seed_hash >> 16u) & 255u) / 255.0f;
                const f32 gust_mul = cfg_.granular_pileup ? (0.14f + 0.26f * h0) : (0.28f + 0.35f * h0);
                const f32 jitter_mul = cfg_.granular_pileup ? 0.85f : 1.70f;
                g.velocity = wdir * (w_str * gust_mul) +
                             Vec3{(h1 - 0.5f) * jitter_mul, (h2 - 0.42f) * jitter_mul, (h0 - 0.5f) * jitter_mul};
                if (mist_spawns_.size() < 14u && (g.seed_hash & 31u) == 0u) {
                    mist_spawns_.push_back({g.position, g.velocity * 0.65f + wdir * (w_str * 0.35f), 0.14f + 0.14f * h1});
                }
                ++n_freed;
                any_moved = true;
            } else {
                ++n_frozen;
            }
            continue;
        }

        if (g.dead) {
            ++n_dead;
            continue;
        }

        if (!cfg_.playing) {
            ++n_freed;
            continue;
        }

        if (g.settled && cfg_.granular_pileup) {
            // Resting sand grain in a dune — stays put unless fade_time expires it
            if (cfg_.fade_time > 0.1f) {
                g.age += safe_dt;
                if (g.age >= cfg_.fade_time) {
                    g.dead = true;
                    g.cur_scale = 0.0f;
                    ++n_dead;
                    any_moved = true;
                    continue;
                }
            }
            g.speed_norm *= 0.85f;
            ++n_freed;
            continue;
        }

        g.age += safe_dt;
        if (cfg_.fade_time > 0.1f && g.age >= cfg_.fade_time) {
            g.dead = true;
            g.cur_scale = 0.0f;
            ++n_dead;
            any_moved = true;
            continue;
        }

        // Divergence-free 3D Curl Turbulence + Wind + Gravity + Aerodynamic Drag!
        // In granular sand mode, ~15% of grains are fine airborne silt (feel more wind/curl),
        // while 85% are heavier quartz sand grains that cascade downward into realistic floor dunes!
        const bool is_fine_silt = cfg_.granular_pileup && ((g.seed_hash & 7u) == 0u);
        const f32 wind_wt = cfg_.granular_pileup ? (is_fine_silt ? 1.05f : 0.34f) : 1.0f;
        const f32 curl_wt = cfg_.granular_pileup ? (is_fine_silt ? 0.90f : 0.28f) : 1.0f;
        const f32 grav_wt = is_fine_silt ? 0.35f : 1.0f;

        const Vec3 p = g.position * c_frq;
        const f32 ph = t * 1.65f;
        const Vec3 curl{
            std::sin(p.y * 1.7f + ph) * std::cos(p.z * 1.4f - ph * 0.7f),
            std::cos(p.z * 1.6f + ph * 0.8f) * std::sin(p.x * 1.3f - ph * 0.5f),
            std::sin(p.x * 1.5f - ph * 0.9f) * std::cos(p.y * 1.6f + ph * 0.6f),
        };
        const Vec3 accel = wdir * (w_str * wind_wt) + curl * (c_str * curl_wt) + Vec3{0.0f, cfg_.gravity_y * grav_wt, 0.0f};
        g.velocity = g.velocity * drag_k + accel * safe_dt;
        g.position = g.position + g.velocity * safe_dt;

        if (cfg_.floor_bounce) {
            if (cfg_.granular_pileup) {
                i32 gx = 0, gz = 0;
                const bool in_grid = pile_idx(g.position.x, g.position.z, gx, gz);
                const usize ci = in_grid ? (static_cast<usize>(gz) * kPileGridRes + static_cast<usize>(gx)) : 0u;
                const f32 dune_h = in_grid ? pile_grid_[ci] : 0.0f;
                const f32 surf_y = cfg_.floor_y + dune_h + g.cur_scale * 0.35f;
                if (g.position.y <= surf_y) {
                    g.position.y = surf_y;
                    // Inelastic granular sand impact (damps vertical bounce almost completely!)
                    if (g.velocity.y < 0.0f) g.velocity.y = -g.velocity.y * 0.06f;
                    g.velocity.x *= 0.64f;
                    g.velocity.z *= 0.64f;

                    // Angle-of-repose avalanche check against 4 neighboring dune cells!
                    f32 best_drop = max_repose_dh;
                    f32 slide_dx = 0.0f, slide_dz = 0.0f;
                    if (in_grid) {
                        static constexpr i32 kDx[4] = {-1, 1, 0, 0};
                        static constexpr i32 kDz[4] = {0, 0, -1, 1};
                        for (int n = 0; n < 4; ++n) {
                            const usize ni = static_cast<usize>(gz + kDz[n]) * kPileGridRes + static_cast<usize>(gx + kDx[n]);
                            const f32 drop = dune_h - pile_grid_[ni];
                            if (drop > best_drop) {
                                best_drop = drop;
                                slide_dx = static_cast<f32>(kDx[n]);
                                slide_dz = static_cast<f32>(kDz[n]);
                            }
                        }
                    }
                    if (slide_dx != 0.0f || slide_dz != 0.0f) {
                        // Too steep! Cascade smoothly down the sand dune slope!
                        const f32 slide_spd = 1.15f + std::min(2.2f, best_drop * 8.0f);
                        g.velocity.x += slide_dx * slide_spd * safe_dt * 12.0f;
                        g.velocity.z += slide_dz * slide_spd * safe_dt * 12.0f;
                    } else {
                        const f32 horiz_spd2 = g.velocity.x * g.velocity.x + g.velocity.z * g.velocity.z;
                        if (horiz_spd2 < 0.75f && std::abs(g.velocity.y) < 0.35f) {
                            // Grain settles into the sand dune and deposits physical sand height!
                            g.settled = true;
                            g.velocity = {0.0f, 0.0f, 0.0f};
                            g.speed_norm = 0.0f;
                            if (in_grid) {
                                const f32 r = std::max(g.cur_scale, 0.008f);
                                const f32 dh = std::clamp((r * r * r * 14.0f) / (kPileCellSize * kPileCellSize), 0.0008f, 0.012f);
                                // Deposit 60% in center + 10% in each of 4 neighbors for silky rounded sand dunes!
                                pile_grid_[ci] = std::min(pile_grid_[ci] + dh * 0.60f, 2.5f);
                                pile_grid_[ci - 1u] += dh * 0.10f;
                                pile_grid_[ci + 1u] += dh * 0.10f;
                                pile_grid_[ci - kPileGridRes] += dh * 0.10f;
                                pile_grid_[ci + kPileGridRes] += dh * 0.10f;
                            }
                        }
                    }
                }
            } else if (g.position.y < cfg_.floor_y) {
                g.position.y = cfg_.floor_y;
                g.velocity.y = std::abs(g.velocity.y) * 0.35f;
                g.velocity.x *= 0.82f;
                g.velocity.z *= 0.82f;
            }
        }

        // Tumbling crystal/sand rotation
        if (g.spin_rate > 0.01f && !g.settled) {
            const Quat dq = quat_axis_angle(g.spin_axis, g.spin_rate * safe_dt);
            g.rotation = math::normalize(quat_mul(dq, g.rotation));
        }

        // Smooth scale fade-out as grains disperse into dust (0 = permanent dunes!)
        f32 fade = 1.0f;
        if (cfg_.fade_time > 0.1f) {
            const f32 u = std::clamp(g.age / cfg_.fade_time, 0.0f, 1.0f);
            fade = (u < 0.55f) ? 1.0f : std::clamp(1.0f - (u - 0.55f) / 0.45f, 0.0f, 1.0f);
        }
        g.cur_scale = g.base_scale * sc_mag * fade;
        g.speed_norm = std::clamp(math::length(g.velocity) / std::max(w_str * 1.35f, 3.0f), 0.0f, 1.0f);
        ++n_freed;
        any_moved = true;
    }

    stats_ = {static_cast<u32>(grains_.size()), n_frozen, n_freed, n_dead};
    return any_moved;
}

} // namespace nova::physics
