#pragma once
// NOVA PRISM :: District Strike / Rock Pillar Tactical RBD Demo
// Faithfully ports the multi-building highway district, layered desert rock pillar,
// incoming missile + smoke trail, HDR volumetric blackbody fire/smoke/shockwave particles,
// dynamic blast craters, progressive Voronoi collapse, and slow-motion strike director.

#include "nova/math/math.hpp"
#include "nova/renderer/mesh.hpp"
#include "nova/renderer/world_renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace nova::guerrilla_strike {

using math::Mat4;
using math::Vec2;
using math::Vec3;
using math::Vec4;

// ---- Procedural District Highway + Desert Canyon Ground Mesh -------------------------
inline renderer::MeshData build_district_highway_mesh() {
    renderer::MeshData m;
    auto push_box = [&](Vec3 center, Vec3 size, Vec4 col, f32 uv_scale = 0.25f) {
        renderer::MeshData b = renderer::make_cube(1.0f);
        for (auto& v : b.vertices) {
            v.position = {v.position.x * size.x + center.x,
                          v.position.y * size.y + center.y,
                          v.position.z * size.z + center.z};
            v.uv = {v.position.x * uv_scale, v.position.z * uv_scale};
            v.color = col;
        }
        const u32 base = static_cast<u32>(m.vertices.size());
        m.vertices.insert(m.vertices.end(), b.vertices.begin(), b.vertices.end());
        for (u32 idx : b.indices) m.indices.push_back(base + idx);
    };

    // 1. Wide warm desert canyon floor (180m x 180m)
    push_box({0.0f, -0.25f, 0.0f}, {180.0f, 0.50f, 180.0f}, {0.74f, 0.54f, 0.36f, 2.0f}, 0.08f);

    // 2. Urban concrete district pad (110m x 78m)
    push_box({0.0f, -0.04f, 0.0f}, {110.0f, 0.12f, 78.0f}, {0.58f, 0.56f, 0.53f, 12.0f}, 0.16f);

    // 3. Dark asphalt highway strip down the center (110m x 13m)
    push_box({0.0f, 0.015f, 0.0f}, {110.0f, 0.05f, 13.0f}, {0.14f, 0.145f, 0.155f, 12.0f}, 0.25f);

    // 4. Raised concrete sidewalks / curbs along both sides of the highway
    push_box({0.0f, 0.08f,  7.3f}, {110.0f, 0.18f, 1.8f}, {0.66f, 0.65f, 0.62f, 12.0f}, 0.3f);
    push_box({0.0f, 0.08f, -7.3f}, {110.0f, 0.18f, 1.8f}, {0.66f, 0.65f, 0.62f, 12.0f}, 0.3f);

    // 5. White highway shoulder lines + dashed yellow centerline
    push_box({0.0f, 0.046f,  5.6f}, {108.0f, 0.012f, 0.18f}, {0.86f, 0.86f, 0.84f, 12.0f}, 0.5f);
    push_box({0.0f, 0.046f, -5.6f}, {108.0f, 0.012f, 0.18f}, {0.86f, 0.86f, 0.84f, 12.0f}, 0.5f);
    for (f32 x = -50.0f; x <= 50.0f; x += 5.5f) {
        push_box({x, 0.047f, 0.0f}, {2.6f, 0.012f, 0.22f}, {0.88f, 0.74f, 0.28f, 12.0f}, 0.5f);
    }

    // 6. Distant desert canyon mesas framing the horizon (gives dramatic rock-strike scale!)
    push_box({-72.0f,  7.0f, -58.0f}, {36.0f, 14.0f, 24.0f}, {0.62f, 0.41f, 0.28f, 1.0f}, 0.05f);
    push_box({ 68.0f,  9.5f, -62.0f}, {42.0f, 19.0f, 28.0f}, {0.58f, 0.39f, 0.27f, 1.0f}, 0.05f);
    push_box({  4.0f, 11.0f, -78.0f}, {56.0f, 22.0f, 26.0f}, {0.56f, 0.38f, 0.26f, 1.0f}, 0.05f);
    return m;
}

// ---- Architectural Multi-Story Concrete & Glass Building Mesh Builder ----------------
// Builds one floor module (floor slab + 4 corner columns + recessed RT glass curtain walls + parapet).
inline renderer::MeshData build_building_floor_mesh(Vec3 size, bool is_roof, Vec3 concrete_tint) {
    renderer::MeshData m;
    auto push_box = [&](Vec3 c, Vec3 s, Vec4 col) {
        renderer::MeshData b = renderer::make_cube(1.0f);
        for (auto& v : b.vertices) {
            v.position = {v.position.x * s.x + c.x, v.position.y * s.y + c.y, v.position.z * s.z + c.z};
            v.uv = {v.position.x * 0.35f, v.position.y * 0.35f + v.position.z * 0.35f};
            v.color = col;
        }
        const u32 base = static_cast<u32>(m.vertices.size());
        m.vertices.insert(m.vertices.end(), b.vertices.begin(), b.vertices.end());
        for (u32 idx : b.indices) m.indices.push_back(base + idx);
    };

    const Vec4 conc{concrete_tint.x, concrete_tint.y, concrete_tint.z, 12.0f}; // clean architectural concrete
    const Vec4 trim{concrete_tint.x * 0.80f, concrete_tint.y * 0.80f, concrete_tint.z * 0.82f, 12.0f};
    const Vec4 glass{0.32f, 0.56f, 0.74f, 13.0f}; // MAT_GLASS: ray-traced sky & fireball reflections!
    const Vec4 steel{0.38f, 0.40f, 0.44f, 11.0f}; // MAT_METAL: window mullions / HVAC

    const f32 hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    // Bottom & top heavy concrete slabs (cantilevered overhang)
    push_box({0.0f, -hy + 0.22f, 0.0f}, {size.x + 0.16f, 0.44f, size.z + 0.16f}, conc);
    push_box({0.0f,  hy - 0.22f, 0.0f}, {size.x + 0.16f, 0.44f, size.z + 0.16f}, conc);

    // 4 heavy corner concrete columns + mid facade piers
    const f32 col_w = 0.62f;
    const f32 col_h = size.y - 0.40f;
    for (f32 sx : {-1.0f, 1.0f}) {
        for (f32 sz : {-1.0f, 1.0f}) {
            push_box({sx * (hx - col_w * 0.5f), 0.0f, sz * (hz - col_w * 0.5f)}, {col_w, col_h, col_w}, conc);
        }
    }
    // Mid vertical piers along wide X facades
    if (size.x > 6.0f) {
        for (f32 sz : {-1.0f, 1.0f}) {
            push_box({0.0f, 0.0f, sz * (hz - 0.24f)}, {0.48f, col_h, 0.48f}, trim);
        }
    }

    // Recessed Ray-Traced Glass Curtain Wall core + metallic horizontal spandrel bar
    push_box({0.0f, 0.0f, 0.0f}, {size.x - 0.55f, size.y - 0.65f, size.z - 0.55f}, glass);
    push_box({0.0f, -hy + 0.55f, 0.0f}, {size.x - 0.30f, 0.14f, size.z - 0.30f}, steel);

    // Rooftop architectural parapet + HVAC penthouse box
    if (is_roof) {
        const f32 ph = 0.65f;
        push_box({0.0f, hy + ph * 0.5f,  hz - 0.18f}, {size.x, ph, 0.34f}, trim);
        push_box({0.0f, hy + ph * 0.5f, -hz + 0.18f}, {size.x, ph, 0.34f}, trim);
        push_box({ hx - 0.18f, hy + ph * 0.5f, 0.0f}, {0.34f, ph, size.z}, trim);
        push_box({-hx + 0.18f, hy + ph * 0.5f, 0.0f}, {0.34f, ph, size.z}, trim);
        push_box({-hx * 0.25f, hy + 0.75f, -hz * 0.20f}, {size.x * 0.32f, 1.35f, size.z * 0.32f}, steel);
    }
    return m;
}

// ---- Layered Desert Rock Pillar Monolith Mesh Builder --------------------------------
inline renderer::MeshData build_rock_strata_mesh(f32 r_bot, f32 r_top, f32 height, u32 seed) {
    renderer::MeshData m;
    constexpr int kSegs = 14;
    constexpr int kRows = 6;
    auto h2 = [&](int a, int b) {
        u32 h = (static_cast<u32>(a) * 374761393u + static_cast<u32>(b) * 668265263u + seed * 2246822519u);
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<f32>((h ^ (h >> 16)) & 0xFFFFu) / 65535.0f;
    };
    const f32 hy = height * 0.5f;
    for (int r = 0; r <= kRows; ++r) {
        const f32 t = static_cast<f32>(r) / static_cast<f32>(kRows);
        const f32 y = -hy + height * t;
        const f32 base_r = r_bot + (r_top - r_bot) * t;
        // Sedimentary horizontal sandstone strata color variation
        const f32 band = 0.5f + 0.5f * std::sin(t * 14.0f + static_cast<f32>(seed));
        const Vec4 col{0.52f + 0.22f * band, 0.34f + 0.16f * band, 0.24f + 0.12f * band, 1.0f}; // MAT_STONE
        for (int s = 0; s <= kSegs; ++s) {
            const int si = s % kSegs;
            const f32 a = (static_cast<f32>(s) / static_cast<f32>(kSegs)) * 2.0f * math::kPi;
            const f32 crag = 0.82f + 0.34f * h2(si, r) + 0.10f * std::sin(a * 3.0f + t * 5.0f);
            const f32 rad = base_r * crag;
            renderer::Vertex v{};
            v.position = {rad * std::cos(a), y, rad * std::sin(a)};
            v.normal = math::normalize(Vec3{std::cos(a), 0.12f, std::sin(a)});
            v.uv = {static_cast<f32>(s) / static_cast<f32>(kSegs) * 2.0f, t * 2.0f};
            v.tangent = {-std::sin(a), 0.0f, std::cos(a), 1.0f};
            v.color = col;
            m.vertices.push_back(v);
        }
    }
    const u32 stride = static_cast<u32>(kSegs + 1);
    for (int r = 0; r < kRows; ++r) {
        for (int s = 0; s < kSegs; ++s) {
            const u32 i0 = static_cast<u32>(r) * stride + static_cast<u32>(s);
            m.indices.insert(m.indices.end(), {i0, i0 + stride, i0 + 1, i0 + 1, i0 + stride, i0 + stride + 1});
        }
    }
    // Top & bottom caps
    auto add_cap = [&](f32 y, f32 rad, f32 ny) {
        const u32 cb = static_cast<u32>(m.vertices.size());
        renderer::Vertex c{};
        c.position = {0, y, 0}; c.normal = {0, ny, 0}; c.uv = {0.5f, 0.5f}; c.tangent = {1, 0, 0, 1};
        c.color = {0.62f, 0.44f, 0.32f, 1.0f};
        m.vertices.push_back(c);
        for (int s = 0; s <= kSegs; ++s) {
            const f32 a = (static_cast<f32>(s) / static_cast<f32>(kSegs)) * 2.0f * math::kPi;
            renderer::Vertex v = c;
            v.position = {rad * std::cos(a), y, rad * std::sin(a)};
            m.vertices.push_back(v);
        }
        for (int s = 0; s < kSegs; ++s) {
            const u32 v0 = cb + 1 + static_cast<u32>(s);
            if (ny > 0.0f) m.indices.insert(m.indices.end(), {cb, v0 + 1, v0});
            else           m.indices.insert(m.indices.end(), {cb, v0, v0 + 1});
        }
    };
    add_cap( hy, r_top * 0.90f,  1.0f);
    add_cap(-hy, r_bot * 0.95f, -1.0f);
    return m;
}

// ---- Volumetric VFX Particle Simulator (Fireball, Rolling Smoke, Shockwave Dust, Trails)
struct VfxParticle {
    Vec3 pos{0, 0, 0};
    Vec3 vel{0, 0, 0};
    f32 radius = 1.0f;
    f32 grow_rate = 1.0f;
    f32 age = 0.0f;
    f32 max_age = 3.0f;
    f32 heat_init = 0.0f;
    f32 opacity = 0.85f;
    f32 drag = 1.2f;
    f32 buoyancy = 1.2f;
    f32 seed = 0.0f;
    f32 kind = 0.0f; // 0=billow fire/smoke, 1=ground shockwave ring, 2=trail
    Vec3 base_color{0.18f, 0.17f, 0.16f};
};

class StrikeVfxSystem {
public:
    void clear() { particles_.clear(); }

    void spawn_trail_puff(Vec3 pos, Vec3 missile_dir) {
        VfxParticle p{};
        p.pos = pos - missile_dir * 0.4f;
        p.vel = {rr(-0.6f, 0.6f), rr(0.3f, 0.9f), rr(-0.6f, 0.6f)};
        p.radius = rr(0.45f, 0.85f);
        p.grow_rate = 1.85f;
        p.max_age = rr(1.8f, 3.2f);
        p.heat_init = 0.35f; // warm exhaust glow that cools quickly into white-grey contrail
        p.opacity = 0.68f;
        p.drag = 1.4f;
        p.buoyancy = 0.45f;
        p.seed = rr(0.0f, 10.0f);
        p.kind = 2.0f;
        p.base_color = {0.72f, 0.70f, 0.68f};
        particles_.push_back(p);
    }

    // Compact volumetric concrete / mortar / ceramic dust burst for NOVA-Apex Multi-Layer Wall Destruction!
    void spawn_wall_dust(Vec3 pos, Vec3 dir, f32 intensity = 1.0f, u8 layer = 2u) {
        if (particles_.size() > 360u) return;
        const int puffs = (layer == 2u) ? 3 : ((layer == 1u) ? 2 : 1);
        for (int i = 0; i < puffs; ++i) {
            VfxParticle p{};
            p.pos = pos + Vec3{rr(-0.08f, 0.08f), rr(-0.08f, 0.08f), rr(-0.06f, 0.06f)};
            const f32 spd = rr(0.45f, 1.85f) * intensity;
            p.vel = {dir.x * spd + rr(-0.55f, 0.55f),
                     dir.y * spd + rr(0.15f, 0.95f),
                     dir.z * spd + rr(-0.55f, 0.55f)};
            p.radius = (layer == 2u ? rr(0.18f, 0.34f) : rr(0.11f, 0.22f)) * std::clamp(intensity, 0.5f, 1.6f);
            p.grow_rate = (layer == 2u) ? rr(0.48f, 0.85f) : rr(0.32f, 0.62f);
            p.max_age = (layer == 2u) ? rr(1.4f, 2.5f) : rr(0.9f, 1.7f);
            p.heat_init = 0.0f;
            p.opacity = (layer == 2u) ? 0.58f : (layer == 1u ? 0.50f : 0.38f);
            p.drag = 2.6f;
            p.buoyancy = -0.18f; // fine stone/plaster dust drifts gently downward & settles!
            p.seed = rr(0.0f, 20.0f);
            p.kind = 0.0f;
            // Layer-accurate dust tint: chalky white plaster (layer 1) vs cool concrete grey (layer 2) vs pale ceramic (layer 0)
            p.base_color = (layer == 1u) ? Vec3{0.84f, 0.81f, 0.76f}
                         : (layer == 0u) ? Vec3{0.74f, 0.78f, 0.80f}
                                         : Vec3{0.62f, 0.60f, 0.57f};
            particles_.push_back(p);
        }
    }

    void spawn_detonation(Vec3 origin, f32 power = 1.0f, f32 ground_y = 0.0f) {
        // 1. Primary incandescent blackbody fireball core (18 dense billowing puffs)
        for (int i = 0; i < 18; ++i) {
            const f32 ang = rr(0.0f, 6.283185f);
            const f32 el = rr(-0.2f, 0.95f);
            const f32 spd = rr(2.5f, 9.5f) * power;
            VfxParticle p{};
            p.pos = origin + Vec3{std::cos(ang) * 0.5f, rr(0.0f, 0.8f), std::sin(ang) * 0.5f};
            p.vel = {std::cos(ang) * spd * (1.0f - el * 0.4f), rr(3.5f, 11.0f) * power, std::sin(ang) * spd * (1.0f - el * 0.4f)};
            p.radius = rr(1.2f, 2.4f) * power;
            p.grow_rate = rr(2.6f, 4.4f) * power;
            p.max_age = rr(2.6f, 4.8f);
            p.heat_init = rr(1.15f, 1.75f);
            p.opacity = 0.94f;
            p.drag = 1.85f;
            p.buoyancy = 2.6f;
            p.seed = rr(0.0f, 20.0f);
            p.kind = 0.0f;
            p.base_color = {0.14f, 0.13f, 0.125f}; // cools into dense charcoal soot smoke!
            particles_.push_back(p);
        }

        // 2. Heavy rising dark mushroom/impact smoke plume (28 billowing clouds)
        for (int i = 0; i < 28; ++i) {
            const f32 ang = rr(0.0f, 6.283185f);
            const f32 spd = rr(3.0f, 12.5f) * power;
            VfxParticle p{};
            p.pos = origin + Vec3{std::cos(ang) * rr(0.6f, 2.0f), rr(0.2f, 1.5f), std::sin(ang) * rr(0.6f, 2.0f)};
            p.vel = {std::cos(ang) * spd, rr(2.5f, 9.5f) * power, std::sin(ang) * spd};
            p.radius = rr(1.5f, 3.0f) * power;
            p.grow_rate = rr(2.2f, 3.8f) * power;
            p.max_age = rr(4.5f, 8.2f);
            p.heat_init = (i < 8) ? rr(0.35f, 0.75f) : 0.0f;
            p.opacity = rr(0.62f, 0.85f);
            p.drag = 1.35f;
            p.buoyancy = rr(1.4f, 2.8f);
            p.seed = rr(0.0f, 30.0f);
            p.kind = 0.0f;
            const f32 g = rr(0.16f, 0.30f);
            p.base_color = {g * 1.08f, g * 1.00f, g * 0.92f};
            particles_.push_back(p);
        }

        // 3. Expanding ground shockwave dust rings (3 concentric rings racing along highway!)
        for (int i = 0; i < 3; ++i) {
            VfxParticle p{};
            p.pos = {origin.x, ground_y + 0.22f + static_cast<f32>(i) * 0.18f, origin.z};
            p.vel = {0.0f, 0.15f, 0.0f};
            p.radius = (2.2f + static_cast<f32>(i) * 1.4f) * power;
            p.grow_rate = (14.5f - static_cast<f32>(i) * 2.5f) * power;
            p.max_age = 1.6f + static_cast<f32>(i) * 0.45f;
            p.heat_init = (i == 0) ? 0.25f : 0.0f;
            p.opacity = 0.72f;
            p.drag = 0.0f;
            p.buoyancy = 0.0f;
            p.seed = rr(0.0f, 12.0f);
            p.kind = 1.0f; // ground shockwave ring
            p.base_color = {0.66f, 0.56f, 0.46f};
            particles_.push_back(p);
        }
    }

    void step(f32 dt) {
        for (auto& p : particles_) {
            p.age += dt;
            const f32 d = std::exp(-p.drag * dt);
            p.vel = p.vel * d;
            p.vel.y += p.buoyancy * dt;
            p.pos = p.pos + p.vel * dt;
            p.radius += p.grow_rate * dt / (1.0f + p.age * 0.85f);
        }
        std::erase_if(particles_, [](const VfxParticle& p) { return p.age >= p.max_age; });
    }

    void emit_to(std::vector<renderer::WorldSettings::VolumetricParticle>& out) const {
        out.reserve(out.size() + particles_.size());
        for (const auto& p : particles_) {
            const f32 t = std::clamp(p.age / std::max(p.max_age, 0.01f), 0.0f, 1.0f);
            // Smooth fade-in and long natural dissipation
            const f32 fade = std::min(1.0f, t * 12.0f) * (1.0f - t) * (1.0f - t * 0.35f);
            // Blackbody fire cools exponentially into dense soot smoke
            const f32 heat = p.heat_init * std::exp(-t * 5.2f);
            renderer::WorldSettings::VolumetricParticle vp{};
            vp.position = p.pos;
            vp.radius = p.radius;
            vp.color = {p.base_color.x, p.base_color.y, p.base_color.z, p.opacity * fade};
            vp.heat = heat;
            vp.age = t;
            vp.seed = p.seed;
            vp.kind = p.kind;
            out.push_back(vp);
        }
    }

    [[nodiscard]] usize count() const noexcept { return particles_.size(); }

private:
    f32 rr(f32 a, f32 b) noexcept {
        rng_ = rng_ * 1664525u + 1013904223u;
        return a + (b - a) * (static_cast<f32>(rng_ >> 8) / 16777216.0f);
    }

    std::vector<VfxParticle> particles_;
    u32 rng_ = 0xCAFEBABEu;
};

} // namespace nova::guerrilla_strike
