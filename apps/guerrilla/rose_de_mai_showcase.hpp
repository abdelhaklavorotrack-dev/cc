#pragma once
// ============================================================================
// NOVA ROSE De mai — Luxury Ray-Traced Perfume Showcase Module
//
// Faithful 1:1 recreation of rose_de_mai_showcase.html powered by NOVA Lumina RT:
//   - Exact beveled crystal glass flacon (double-walled outer + inner cavity)
//   - Live 120 Hz sloshing perfume liquid mesh (4 standing wave modes, 4 ripples,
//     wall meniscus, rising micro-bubbles, volume-preserving 15..92 ml fill)
//   - Curved crystal dip tube, gunmetal collar, hidden atomizer nozzle,
//     animated multi-material cap (skirt + diamond knurl band + mirror chrome
//     bevel + recessed top Crown-M logo medallion)
//   - Procedural OpenPBR texture generators (Knurled Diamond Band, Crown-M Logo,
//     1024x1024 Embossed "ROSE / De mai" Glass Label, Plum Velvet Cyclorama)
//   - Synthesized 48 kHz Cap Pop & Perfume Spritz audio clips
//   - 3D Volumetric Mist Particle emitter for WorldSettings::particles
// ============================================================================

#include "nova/audio/spatial_audio.hpp"
#include "nova/core/types.hpp"
#include "nova/math/math.hpp"
#include "nova/renderer/hdri_loader.hpp"
#include "nova/renderer/world_renderer.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace guerrilla::rose {

using nova::f32;
using nova::f64;
using nova::u8;
using nova::u32;
using nova::usize;
using namespace nova::math;

inline constexpr f32 kPi = 3.14159265359f;

enum class LightPreset : int {
    AdStudio = 0,
    SoftStudio = 1,
    Sunlight = 2,
    MotionGraphic = 3,
};

enum class CameraPreset : int {
    Hero = 0,
    Front = 1,
    TopLogo = 2,
    KnurlDetail = 3,
};

struct CameraRigPreset {
    f32 theta = 0.56f;
    f32 phi = 1.04f;
    f32 zoom = 0.92f;
    Vec3 target{0.0f, 0.56f, 0.0f};
};

inline constexpr std::array<CameraRigPreset, 4> kCameraPresets{{
    {0.56f, 1.04f, 0.92f, {0.00f, 0.56f, 0.00f}}, // Hero
    {0.00f, 1.48f, 1.00f, {0.00f, 0.45f, 0.00f}}, // Front
    {0.18f, 0.48f, 0.72f, {0.00f, 1.55f, 0.00f}}, // Top Cap Logo
    {0.85f, 1.15f, 0.62f, {0.22f, 1.68f, 0.00f}}, // Knurl Detail
}};

// ---- Math & SDF helpers matching rose_de_mai_showcase.html 1:1 ----
inline f32 sst(f32 a, f32 b, f32 x) noexcept {
    const f32 t = std::clamp((x - a) / (b - a + 1e-6f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline f32 sd_round_rect_2d(Vec2 p, Vec2 b, f32 r) noexcept {
    const Vec2 q{std::abs(p.x) - b.x, std::abs(p.y) - b.y};
    const f32 out = std::hypot(std::max(q.x, 0.0f), std::max(q.y, 0.0f));
    const f32 in = std::min(std::max(q.x, q.y), 0.0f);
    return out + in - r;
}

inline f32 sd_seg_2d(Vec2 p, Vec2 a, Vec2 b) noexcept {
    const Vec2 pa{p.x - a.x, p.y - a.y};
    const Vec2 ba{b.x - a.x, b.y - a.y};
    const f32 h = std::clamp((pa.x * ba.x + pa.y * ba.y) / (ba.x * ba.x + ba.y * ba.y + 1e-6f), 0.0f, 1.0f);
    return std::hypot(pa.x - ba.x * h, pa.y - ba.y * h);
}

// Exact Crown + M + twin dots top-cap emblem from rose_de_mai_showcase.html
inline f32 logo_sdf(Vec2 uv) noexcept {
    const Vec2 p{uv.x * 3.5f, uv.y * 3.5f};
    const f32 c_top = p.y - (0.47f - 0.17f * (1.0f - std::min(p.x * p.x * 2.2f, 1.0f)));
    const f32 c_bot = 0.12f - p.y;
    const f32 c_side = std::abs(p.x) - (0.28f + (p.y - 0.12f) * 0.45f);
    const f32 crown = std::max(std::max(c_top, c_bot), c_side);
    const f32 m1 = sd_seg_2d(p, {-0.34f, -0.42f}, {-0.16f, -0.02f});
    const f32 m2 = sd_seg_2d(p, {-0.16f, -0.02f}, {0.00f, -0.26f});
    const f32 m3 = sd_seg_2d(p, {0.00f, -0.26f}, {0.16f, -0.02f});
    const f32 m4 = sd_seg_2d(p, {0.16f, -0.02f}, {0.34f, -0.42f});
    const f32 m_let = std::min(std::min(m1, m2), std::min(m3, m4)) - 0.036f;
    const f32 dl = std::hypot(p.x + 0.36f, p.y + 0.06f) - 0.040f;
    const f32 dr = std::hypot(p.x - 0.36f, p.y + 0.06f) - 0.040f;
    return std::min(crown, std::min(m_let, std::min(dl, dr)));
}

// Compute exact superellipse / rounded-bevel cross-section radius for ray angle (cosA, sinA)
inline Vec2 rounded_box_perimeter(f32 ang, f32 hx, f32 hz, f32 corner_r, f32 diag_bevel = 0.0f) noexcept {
    const f32 dx = std::cos(ang);
    const f32 dz = std::sin(ang);
    // Binary search radial distance r where sd_round_rect_2d((r*dx, r*dz), (hx, hz), corner_r) == 0
    f32 lo = 0.0f;
    f32 hi = std::hypot(hx + corner_r, hz + corner_r) * 1.2f;
    for (int i = 0; i < 16; ++i) {
        const f32 mid = 0.5f * (lo + hi);
        const Vec2 pt{dx * mid, dz * mid};
        f32 d = sd_round_rect_2d(pt, {hx, hz}, corner_r);
        if (diag_bevel > 0.0f) {
            const f32 bv = (std::abs(pt.x) * 0.72f + std::abs(pt.y) * 0.72f) - diag_bevel;
            d = std::max(d, bv * 0.55f);
        }
        if (d < 0.0f) lo = mid;
        else hi = mid;
    }
    const f32 r = 0.5f * (lo + hi);
    return {dx * r, dz * r};
}

// ---- Exact 120 Hz Rigid-Body + Sloshing Liquid + Bubble Physics ----
struct RosePhysics {
    static constexpr f32 kGravity = 56.0f;

    Vec3 c{0.0f, 0.0f, 0.0f};
    Vec3 v{0.0f, 0.0f, 0.0f};
    Quat q{0.0f, 0.0f, 0.0f, 1.0f}; // NOVA Quat is (x, y, z, w)
    Vec3 w{0.0f, 0.0f, 0.0f};

    Vec3 n{0.0f, 1.0f, 0.0f};
    Vec3 nv{0.0f, 0.0f, 0.0f};
    std::array<f32, 4> a{0.0f, 0.0f, 0.0f, 0.0f};
    std::array<f32, 4> av{0.0f, 0.0f, 0.0f, 0.0f};

    f32 d = 0.54f;
    f32 fill_frac = 0.84f; // 0.15 .. 0.92 (15 ml .. 92 ml)
    f32 shake_t = 0.0f;
    bool active = false;
    bool wake = true;
    f32 sim_accum = 0.0f;

    struct Ripple {
        Vec3 center{};
        f32 age = 0.0f;
        f32 amp = 0.0f;
    };
    std::array<Ripple, 4> ripples{};
    u32 rip_next = 0u;
    f32 rip_cool = 0.0f;
    Vec3 prev_force{0.0f, 0.0f, 0.0f};
    f32 trem = 0.0f;
    f32 bub_e = 0.0f;
    Vec3 bub_off{0.0f, 0.0f, 0.0f};
    f32 time = 0.0f;

    bool cap_open = false;
    f32 cap_lift = 0.0f;
    f32 cap_target = 0.0f;
    bool pending_spray = false;
    u32 rng_state = 0x524F5345u;

    f32 next_rand() noexcept {
        rng_state = rng_state * 1664525u + 1013904223u;
        return static_cast<f32>((rng_state >> 8u) & 0xFFFFFFu) / static_cast<f32>(0xFFFFFFu);
    }

    void reset() noexcept {
        *this = RosePhysics{};
        d = solve_d();
    }

    void trigger_shake() noexcept {
        shake_t = 0.001f;
        wake = true;
        active = true;
    }

    void set_fill_ml(f32 ml) noexcept {
        fill_frac = std::clamp(ml / 100.0f, 0.15f, 0.92f);
        d = solve_d();
        wake = true;
    }

    bool toggle_cap() noexcept {
        cap_open = !cap_open;
        cap_target = cap_open ? 1.02f : 0.0f;
        wake = true;
        active = true;
        return cap_open;
    }

    [[nodiscard]] f32 cav_fill_frac(const Vec3& normal, f32 plane_d) const noexcept {
        int count = 0;
        int total = 0;
        for (int ix = -3; ix <= 3; ++ix) {
            const f32 x = static_cast<f32>(ix) * 0.21f;
            for (int iy = -4; iy <= 4; ++iy) {
                const f32 y = 0.06f + static_cast<f32>(iy) * 0.20f;
                for (int iz = -2; iz <= 2; ++iz) {
                    const f32 z = static_cast<f32>(iz) * 0.16f;
                    ++total;
                    if (normal.x * x + normal.y * y + normal.z * z < plane_d) ++count;
                }
            }
        }
        return static_cast<f32>(count) / static_cast<f32>(std::max(1, total));
    }

    [[nodiscard]] f32 solve_d() const noexcept {
        f32 lo = -0.82f;
        f32 hi = 0.94f;
        for (int i = 0; i < 18; ++i) {
            const f32 mid = 0.5f * (lo + hi);
            if (cav_fill_frac(n, mid) < fill_frac) lo = mid;
            else hi = mid;
        }
        return 0.5f * (lo + hi);
    }

    void spawn_ripple(f32 strength) noexcept {
        auto& r = ripples[rip_next];
        rip_next = (rip_next + 1u) % 4u;
        r.center = {(next_rand() - 0.5f) * 0.90f, d, (next_rand() - 0.5f) * 0.45f};
        r.age = 0.0f;
        r.amp = 0.006f + 0.014f * std::clamp(strength, 0.0f, 1.0f);
    }

    [[nodiscard]] Mat4 rotation_mat() const noexcept {
        return to_mat4(q);
    }

    [[nodiscard]] Vec3 rotate_vec(const Vec3& vec) const noexcept {
        const Mat4 m = to_mat4(q);
        return {
            m.m[0][0] * vec.x + m.m[1][0] * vec.y + m.m[2][0] * vec.z,
            m.m[0][1] * vec.x + m.m[1][1] * vec.y + m.m[2][1] * vec.z,
            m.m[0][2] * vec.x + m.m[1][2] * vec.y + m.m[2][2] * vec.z,
        };
    }

    [[nodiscard]] Vec3 inv_rotate_vec(const Vec3& vec) const noexcept {
        const Mat4 m = to_mat4(q);
        return {
            m.m[0][0] * vec.x + m.m[0][1] * vec.y + m.m[0][2] * vec.z,
            m.m[1][0] * vec.x + m.m[1][1] * vec.y + m.m[1][2] * vec.z,
            m.m[2][0] * vec.x + m.m[2][1] * vec.y + m.m[2][2] * vec.z,
        };
    }

    // Evaluate surface height Y at local (x, z) inside cavity (matching lvl() in HTML)
    [[nodiscard]] f32 surface_y_at(f32 x, f32 z, f32 wall_dist) const noexcept {
        const f32 u = std::clamp((x + 0.70f) / 1.40f, 0.0f, 1.0f);
        const f32 wsum = a[0] * std::cos(kPi * u) + a[1] * std::cos(2.0f * kPi * u) +
                         a[2] * std::cos(3.0f * kPi * u) + a[3] * std::cos(4.0f * kPi * u);
        const f32 meniscus = 0.024f * std::exp(-std::max(wall_dist, 0.0f) * 48.0f);
        f32 rip = 0.0f;
        for (const auto& r : ripples) {
            if (r.amp > 0.0f) {
                const f32 dd = std::hypot(x - r.center.x, z - r.center.z) - (0.05f + 0.75f * r.age);
                const f32 sg = 0.025f + 0.045f * r.age;
                rip += r.amp * std::exp(-1.45f * r.age) * std::exp(-(dd * dd) / sg) *
                       std::cos(44.0f * dd) / (1.0f + 2.0f * r.age);
            }
        }
        if (trem > 0.01f) {
            const f32 tb = trem * trem * 0.4f + trem * 0.6f;
            rip += tb * (0.022f * std::sin(x * 7.5f + time * 9.0f) * std::cos(z * 9.2f - time * 7.0f) +
                         0.010f * std::sin((x + z) * 15.0f + time * 14.0f));
        }
        const f32 ny = std::max(0.25f, n.y);
        const f32 plane_y = (d - n.x * x - n.z * z) / ny;
        const f32 y = plane_y + wsum + meniscus + rip * sst(0.0f, 0.08f, wall_dist);
        return std::clamp(y, -0.78f, 0.88f);
    }

    // Returns true on the exact frame pending_spray should fire!
    bool update(f32 dt) noexcept {
        bool fire_spray = false;
        if (!active && !wake) return false;
        wake = false;
        sim_accum += std::min(dt, 0.05f);
        constexpr f32 h = 1.0f / 120.0f;
        int steps = 0;
        while (sim_accum >= h && steps < 8) {
            step_sub(h, fire_spray);
            sim_accum -= h;
            ++steps;
        }
        if (sim_accum > h) sim_accum = 0.0f;
        d = solve_d();

        f32 mod_e = 0.0f;
        for (int i = 0; i < 4; ++i) mod_e += a[i] * a[i] + av[i] * av[i];
        const f32 sv = dot(v, v) + dot(w, w) + dot(nv, nv);
        bool any_rip = false;
        for (const auto& r : ripples) if (r.amp > 0.0f) any_rip = true;
        active = (shake_t > 0.0f) || sv > 1e-5f || mod_e > 1e-6f || length(c) > 2e-3f ||
                 (1.0f - q.w * q.w) > 1e-4f || (1.0f - dot(n, inv_rotate_vec({0, 1, 0}))) > 1e-3f ||
                 any_rip || trem > 0.012f || bub_e > 0.01f || std::abs(cap_lift - cap_target) > 0.002f;
        return fire_spray;
    }

    // External-transform mode for reusable ROSE De mai Bottle prop in any Studio scene:
    // the bottle's world orientation & acceleration come from the user's Gizmo / rigid body,
    // while the 120 Hz sloshing liquid normal, 4 standing waves, ripples & micro-bubbles remain 100% live!
    bool update_attached(f32 dt, const Vec3& ext_accel_world, const Quat& ext_q) noexcept {
        bool fire_spray = false;
        const f32 ql = std::sqrt(ext_q.x * ext_q.x + ext_q.y * ext_q.y + ext_q.z * ext_q.z + ext_q.w * ext_q.w);
        if (ql > 1e-6f) {
            q = {ext_q.x / ql, ext_q.y / ql, ext_q.z / ql, ext_q.w / ql};
        }
        const f32 alen = length(ext_accel_world);
        const f32 tilt_err = 1.0f - dot(n, inv_rotate_vec({0.0f, 1.0f, 0.0f}));
        if (alen > 0.25f || tilt_err > 1e-3f) {
            wake = true;
            active = true;
        }
        if (!active && !wake) return false;
        wake = false;
        sim_accum += std::min(dt, 0.05f);
        constexpr f32 h = 1.0f / 120.0f;
        int steps = 0;
        while (sim_accum >= h && steps < 8) {
            step_sub_attached(h, ext_accel_world, fire_spray);
            sim_accum -= h;
            ++steps;
        }
        if (sim_accum > h) sim_accum = 0.0f;
        d = solve_d();

        f32 mod_e = 0.0f;
        for (int i = 0; i < 4; ++i) mod_e += a[i] * a[i] + av[i] * av[i];
        const f32 sv = dot(nv, nv);
        bool any_rip = false;
        for (const auto& r : ripples) if (r.amp > 0.0f) any_rip = true;
        active = (shake_t > 0.0f) || alen > 0.25f || sv > 1e-5f || mod_e > 1e-6f ||
                 (1.0f - dot(n, inv_rotate_vec({0.0f, 1.0f, 0.0f}))) > 1e-3f ||
                 any_rip || trem > 0.012f || bub_e > 0.01f || std::abs(cap_lift - cap_target) > 0.002f;
        return fire_spray;
    }

private:
    void step_sub_attached(f32 dt, const Vec3& ext_accel_world, bool& fire_spray) noexcept {
        Vec3 F = ext_accel_world;
        if (shake_t > 0.0f) {
            const f32 tt = shake_t;
            const f32 env = std::sin(kPi * std::min(tt / 1.35f, 1.0f));
            F.x += 42.0f * env * std::sin(2.0f * kPi * 3.8f * tt);
            F.y += 18.0f * env * std::sin(2.0f * kPi * 5.2f * tt + 1.0f);
            F.z += 16.0f * env * std::sin(2.0f * kPi * 4.3f * tt + 2.0f);
            shake_t += dt;
            if (shake_t > 1.35f) shake_t = 0.0f;
        }
        const f32 dF = length(F - prev_force);
        prev_force = F;
        rip_cool -= dt;
        if (dF > 1.8f && rip_cool <= 0.0f) {
            spawn_ripple(std::min(1.0f, (dF - 1.8f) / 18.0f));
            rip_cool = 0.08f;
        }
        trem = std::min(1.0f, trem + dF * 0.009f);

        const Vec3 ab = inv_rotate_vec(F);
        const Vec3 gb = inv_rotate_vec({0.0f, -kGravity, 0.0f});
        const Vec3 ge = gb - ab;
        const f32 gl = length(ge);
        if (gl > 1.0f) {
            const Vec3 nt = ge * (-1.0f / gl);
            constexpr f32 wn = 16.0f;
            constexpr f32 zt = 0.12f;
            nv = nv + ((nt - n) * (wn * wn) - nv * (2.0f * zt * wn)) * dt;
            n = normalize(n + nv * dt);
        }

        for (int m = 0; m < 4; ++m) {
            const f32 wm = 7.2f * static_cast<f32>(m + 1);
            const f32 fm = (0.11f / static_cast<f32>(m + 1)) * (ab.x + 0.55f * ab.z);
            av[m] += (fm - wm * wm * a[m] - 2.0f * 0.085f * wm * av[m]) * dt;
            a[m] = std::clamp(a[m] + av[m] * dt, -0.14f, 0.14f);
        }

        for (auto& r : ripples) {
            if (r.amp > 0.0f) {
                r.age += dt;
                if (r.age > 2.5f || r.amp * std::exp(-1.45f * r.age) < 0.0002f) r.amp = 0.0f;
            }
        }
        const f32 flen = length(F);
        trem = std::max(trem * std::exp(-0.95f * dt),
                        std::min(1.0f, std::max(0.0f, flen - 6.0f) / 28.0f) * 0.65f);

        time += dt;
        if (flen > 5.0f) bub_e = std::min(1.0f, bub_e + (flen - 5.0f) * 0.045f * dt);
        bub_e = std::max(0.0f, bub_e - 0.18f * dt);
        const f32 rs = 0.42f * (0.6f + 0.4f * bub_e);
        bub_off.x += (n.x * rs + std::sin(time * 8.5f) * 0.15f * bub_e) * dt;
        bub_off.y += (n.y * rs + std::cos(time * 7.0f) * 0.15f * bub_e) * dt;
        bub_off.z += (n.z * rs + std::sin(time * 5.2f + 1.0f) * 0.15f * bub_e) * dt;

        cap_lift += (cap_target - cap_lift) * std::min(1.0f, dt * 8.5f);
        if (std::abs(cap_lift - cap_target) < 0.003f) cap_lift = cap_target;
        if (pending_spray && cap_lift > 0.85f) {
            pending_spray = false;
            fire_spray = true;
        }
    }

    void step_sub(f32 dt, bool& fire_spray) noexcept {
        Vec3 F = c * -10.5f + v * -5.6f;
        Vec3 T{0.0f, 0.0f, 0.0f};

        // Restoring quaternion torque
        f32 qw = q.w;
        Vec3 qv{q.x, q.y, q.z};
        if (qw < 0.0f) { qw = -qw; qv = qv * -1.0f; }
        const f32 s = length(qv);
        const f32 ang = 2.0f * std::atan2(s, qw);
        if (s > 1e-6f) T = T + qv * (-12.0f * ang / s);
        T = T + w * -5.2f;

        if (shake_t > 0.0f) {
            const f32 tt = shake_t;
            const f32 env = std::sin(kPi * std::min(tt / 1.35f, 1.0f));
            F.x += 54.0f * env * std::sin(2.0f * kPi * 3.8f * tt);
            F.y += 24.0f * env * std::sin(2.0f * kPi * 5.2f * tt + 1.0f);
            F.z += 18.0f * env * std::sin(2.0f * kPi * 4.3f * tt + 2.0f);
            T.z += -18.0f * env * std::cos(2.0f * kPi * 3.8f * tt);
            T.x += 9.0f * env * std::sin(2.0f * kPi * 4.3f * tt);
            shake_t += dt;
            if (shake_t > 1.35f) shake_t = 0.0f;
        }

        const f32 dF = length(F - prev_force);
        prev_force = F;
        rip_cool -= dt;
        if (dF > 2.2f && rip_cool <= 0.0f) {
            spawn_ripple(std::min(1.0f, (dF - 2.2f) / 22.0f));
            rip_cool = 0.08f;
        }
        trem = std::min(1.0f, trem + dF * (shake_t > 0.0f ? 0.014f : 0.003f));

        v = v + F * dt;
        c = c + v * dt;
        const f32 cl = length(c);
        if (cl > 0.65f) c = c * (0.65f / cl);

        w = w + T * (dt / 0.65f);
        const f32 wl = length(w);
        if (wl > 8.0f) w = w * (8.0f / wl);

        // Integrate quaternion
        const Quat dq{
            0.5f * ( q.w * w.x + w.y * q.z - w.z * q.y),
            0.5f * ( q.w * w.y + w.z * q.x - w.x * q.z),
            0.5f * ( q.w * w.z + w.x * q.y - w.y * q.x),
           -0.5f * ( q.x * w.x + q.y * w.y + q.z * w.z),
        };
        q.x += dq.x * dt; q.y += dq.y * dt; q.z += dq.z * dt; q.w += dq.w * dt;
        const f32 ql = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        if (ql > 1e-6f) { q.x /= ql; q.y /= ql; q.z /= ql; q.w /= ql; }

        // Effective gravity in bottle local space drives liquid slosh normal
        const Vec3 ab = inv_rotate_vec(F);
        const Vec3 gb = inv_rotate_vec({0.0f, -kGravity, 0.0f});
        const Vec3 ge = gb - ab;
        const f32 gl = length(ge);
        if (gl > 1.0f) {
            const Vec3 nt = ge * (-1.0f / gl);
            constexpr f32 wn = 16.0f;
            constexpr f32 zt = 0.11f;
            nv = nv + ((nt - n) * (wn * wn) - nv * (2.0f * zt * wn)) * dt;
            n = normalize(n + nv * dt);
        }

        // 4 standing wave modes
        for (int m = 0; m < 4; ++m) {
            const f32 wm = 7.2f * static_cast<f32>(m + 1);
            const f32 fm = (0.11f / static_cast<f32>(m + 1)) * ab.x;
            av[m] += (fm - wm * wm * a[m] - 2.0f * 0.08f * wm * av[m]) * dt;
            a[m] = std::clamp(a[m] + av[m] * dt, -0.14f, 0.14f);
        }

        for (auto& r : ripples) {
            if (r.amp > 0.0f) {
                r.age += dt;
                if (r.age > 2.5f || r.amp * std::exp(-1.45f * r.age) < 0.0002f) r.amp = 0.0f;
            }
        }
        trem = std::max(trem * std::exp(-0.95f * dt),
                        std::min(1.0f, std::max(0.0f, length(F) - 18.0f) / 40.0f) * (shake_t > 0.0f ? 1.0f : 0.1f));

        time += dt;
        if (shake_t > 0.0f) bub_e = std::min(1.0f, bub_e + std::max(0.0f, length(F) - 18.0f) * 0.055f * dt);
        bub_e = std::max(0.0f, bub_e - 0.18f * dt);
        const f32 rs = 0.42f * (0.6f + 0.4f * bub_e);
        bub_off.x += (n.x * rs + std::sin(time * 8.5f) * 0.15f * bub_e) * dt;
        bub_off.y += (n.y * rs + std::cos(time * 7.0f) * 0.15f * bub_e) * dt;
        bub_off.z += (n.z * rs + std::sin(time * 5.2f + 1.0f) * 0.15f * bub_e) * dt;

        cap_lift += (cap_target - cap_lift) * std::min(1.0f, dt * 8.5f);
        if (std::abs(cap_lift - cap_target) < 0.003f) cap_lift = cap_target;
        if (pending_spray && cap_lift > 0.85f) {
            pending_spray = false;
            fire_spray = true;
        }
    }
};

// ---- 3D Volumetric Perfume Mist Particles ----
struct RoseMistSystem {
    struct Drop {
        Vec3 pos{};
        Vec3 vel{};
        f32 radius = 0.04f;
        f32 age = 0.0f;
        f32 max_age = 1.4f;
        f32 seed = 0.0f;
    };
    std::vector<Drop> drops;
    u32 rng = 0xDE4A19u;

    f32 rnd() noexcept {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<f32>((rng >> 8u) & 0xFFFFFFu) / static_cast<f32>(0xFFFFFFu);
    }

    void emit_spritz(const Vec3& nozzle_world, const Vec3& fwd_world, const Vec3& right_world, const Vec3& up_world) {
        drops.reserve(drops.size() + 56u);
        for (int i = 0; i < 56; ++i) {
            const f32 spread_x = (rnd() - 0.5f) * 0.68f;
            const f32 spread_y = (rnd() - 0.35f) * 0.58f;
            const Vec3 dir = normalize(fwd_world + right_world * spread_x + up_world * spread_y);
            const f32 spd = 1.15f + rnd() * 2.45f;
            Drop d{};
            d.pos = nozzle_world + dir * (0.02f + rnd() * 0.06f);
            d.vel = dir * spd;
            d.radius = 0.045f + rnd() * 0.065f;
            d.age = 0.0f;
            d.max_age = 0.85f + rnd() * 0.95f;
            d.seed = rnd() * 64.0f;
            drops.push_back(d);
        }
    }

    void update(f32 dt) noexcept {
        const f32 drag = std::exp(-2.6f * dt);
        for (usize i = drops.size(); i > 0; --i) {
            auto& d = drops[i - 1];
            d.age += dt;
            if (d.age >= d.max_age) {
                drops[i - 1] = drops.back();
                drops.pop_back();
                continue;
            }
            d.pos = d.pos + d.vel * dt;
            d.vel = d.vel * drag + Vec3{0.0f, 0.22f * dt, 0.0f};
            d.radius += 0.14f * dt;
        }
    }

    void emit_to(std::vector<nova::renderer::WorldSettings::VolumetricParticle>& out) const {
        for (const auto& d : drops) {
            const f32 t = std::clamp(d.age / std::max(0.01f, d.max_age), 0.0f, 1.0f);
            const f32 fade = (1.0f - t) * (1.0f - t) * sst(0.0f, 0.08f, t);
            nova::renderer::WorldSettings::VolumetricParticle vp{};
            vp.position = d.pos;
            vp.radius = d.radius;
            vp.color = {0.99f, 0.78f, 0.90f, std::clamp(fade * 0.52f, 0.0f, 0.65f)};
            vp.heat = 0.0f;
            vp.age = t;
            vp.seed = d.seed;
            vp.kind = 0.0f;
            out.push_back(vp);
        }
    }
};

// ---- Procedural Geometry Builders (Exact ROSE De mai Proportions) ----
inline void compute_smooth_normals(nova::renderer::MeshData& m) noexcept {
    for (auto& v : m.vertices) v.normal = {0.0f, 0.0f, 0.0f};
    for (usize i = 0; i + 2 < m.indices.size(); i += 3) {
        const u32 ia = m.indices[i], ib = m.indices[i + 1], ic = m.indices[i + 2];
        const Vec3 ab = m.vertices[ib].position - m.vertices[ia].position;
        const Vec3 ac = m.vertices[ic].position - m.vertices[ia].position;
        const Vec3 fn = cross(ab, ac);
        m.vertices[ia].normal = m.vertices[ia].normal + fn;
        m.vertices[ib].normal = m.vertices[ib].normal + fn;
        m.vertices[ic].normal = m.vertices[ic].normal + fn;
    }
    for (auto& v : m.vertices) {
        const f32 l = length(v.normal);
        v.normal = (l > 1e-6f) ? (v.normal * (1.0f / l)) : Vec3{0.0f, 1.0f, 0.0f};
        const Vec3 t = normalize(Vec3{-v.normal.z, 0.0f, v.normal.x + 1e-4f});
        v.tangent = {t.x, t.y, t.z, -1.0f};
    }
}

// Helper: build a closed lofted shell with rounded-box cross sections (invert=true for inner glass cavity)
inline void append_lofted_flacon_shell(nova::renderer::MeshData& m,
                                       const std::vector<std::array<f32, 5>>& rings, // {y, hx, hz, r, diag_bevel}
                                       int segs, bool invert, const Vec4& vcol) {
    const u32 base_v = static_cast<u32>(m.vertices.size());
    const int nrings = static_cast<int>(rings.size());
    for (int ri = 0; ri < nrings; ++ri) {
        const f32 y = rings[ri][0];
        const f32 hx = rings[ri][1];
        const f32 hz = rings[ri][2];
        const f32 cr = rings[ri][3];
        const f32 bv = rings[ri][4];
        const f32 v_coord = static_cast<f32>(ri) / static_cast<f32>(std::max(1, nrings - 1));
        for (int si = 0; si <= segs; ++si) {
            const f32 u = static_cast<f32>(si) / static_cast<f32>(segs);
            const f32 ang = u * 2.0f * kPi;
            const Vec2 xz = (hx + cr <= 1e-4f && hz + cr <= 1e-4f)
                                ? Vec2{0.0f, 0.0f}
                                : rounded_box_perimeter(ang, hx, hz, cr, bv);
            m.vertices.push_back({{xz.x, y, xz.y}, {0.0f, 1.0f, 0.0f}, vcol, {u, v_coord}, {1.0f, 0.0f, 0.0f, -1.0f}});
        }
    }
    const u32 stride = static_cast<u32>(segs + 1);
    for (int ri = 0; ri + 1 < nrings; ++ri) {
        for (int si = 0; si < segs; ++si) {
            const u32 a = base_v + static_cast<u32>(ri) * stride + static_cast<u32>(si);
            const u32 b = a + 1u;
            const u32 c = a + stride;
            const u32 d = c + 1u;
            // Perimeter angle (cos, sin) runs CW viewed from +Y, so (a,d,b) / (a,c,d) faces OUTWARD!
            if (!invert) {
                m.indices.insert(m.indices.end(), {a, d, b, a, c, d});
            } else {
                m.indices.insert(m.indices.end(), {a, b, d, a, d, c});
            }
        }
    }
}

// ---- Exact 3D SDF Functions matching rose_de_mai_showcase.html 1:1 ----
inline f32 smin_poly(f32 a, f32 b, f32 k) noexcept {
    const f32 h = std::max(k - std::abs(a - b), 0.0f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}

inline f32 smax_poly(f32 a, f32 b, f32 k) noexcept {
    return -smin_poly(-a, -b, k);
}

inline f32 sd_round_box_3d(Vec3 p, Vec3 b, f32 r) noexcept {
    const Vec3 q{std::abs(p.x) - b.x, std::abs(p.y) - b.y, std::abs(p.z) - b.z};
    const f32 out = std::sqrt(std::max(q.x, 0.0f) * std::max(q.x, 0.0f) +
                              std::max(q.y, 0.0f) * std::max(q.y, 0.0f) +
                              std::max(q.z, 0.0f) * std::max(q.z, 0.0f));
    const f32 in = std::min(std::max(q.x, std::max(q.y, q.z)), 0.0f);
    return out + in - r;
}

inline f32 sd_capped_cyl_3d(Vec3 p, f32 h, f32 r) noexcept {
    const f32 dx = std::hypot(p.x, p.z) - r;
    const f32 dy = std::abs(p.y) - h;
    return std::min(std::max(dx, dy), 0.0f) +
           std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f));
}

// Exact outer crystal flacon SDF (HTML dOuter: beveled body + smooth smin shoulder-to-neck fillet)
inline f32 sdf_rose_outer(Vec3 p) noexcept {
    const f32 sh = sst(0.84f, 1.12f, p.y);
    const f32 taper = 1.0f - 0.06f * sh;
    const Vec3 q{p.x / taper, p.y, p.z / taper};
    f32 body = sd_round_box_3d(q, {0.71f, 1.00f, 0.37f}, 0.13f);
    const f32 bevel = (std::abs(p.x) * 0.72f + std::abs(p.z) * 0.72f) - 0.89f;
    body = smax_poly(body, bevel * 0.55f, 0.024f);
    const f32 neck = sd_capped_cyl_3d(p - Vec3{0.0f, 1.20f, 0.0f}, 0.15f, 0.255f) - 0.004f;
    return smin_poly(body, neck, 0.055f);
}

// Exact inner crystal cavity SDF (HTML dCav: arched perfume chamber)
inline f32 sdf_rose_cavity(Vec3 p) noexcept {
    const f32 arch = sst(0.62f, 0.96f, p.y);
    const Vec3 b{0.57f - 0.09f * arch, 0.76f, 0.27f - 0.05f * arch};
    return sd_round_box_3d(p - Vec3{0.0f, 0.06f, 0.0f}, b, 0.12f);
}

// Exact gunmetal collar SDF (seated flush on glass shoulder y=1.122..1.422, crisp 0.008 CNC chamfer)
inline f32 sdf_rose_collar(Vec3 p) noexcept {
    return sd_capped_cyl_3d(p - Vec3{0.0f, 1.272f, 0.0f}, 0.142f, 0.295f) - 0.008f;
}

// Exact unified cap SDF (HTML dCap: flared gunmetal skirt + smin(0.028) solid underside bridge + knurl block + top/bot bevels)
inline f32 sdf_rose_cap(Vec3 p) noexcept {
    const f32 ft = std::clamp((p.y - 1.38f) / 0.30f, 0.0f, 1.0f);
    const f32 flare = ft * ft;
    const Vec2 skirt_half{lerp(0.02f, 0.46f, flare), lerp(0.02f, 0.16f, flare)};
    const f32 skirt_rad = lerp(0.285f, 0.22f, flare);
    const f32 skirt_2d = sd_round_rect_2d({p.x, p.z}, skirt_half, skirt_rad);
    const f32 skirt_y = std::max(1.38f - p.y, p.y - 1.70f);
    const f32 skirt = smax_poly(skirt_2d, skirt_y, 0.006f);

    const f32 top_bevel = sst(2.13f, 2.24f, p.y);
    const f32 bot_bevel = sst(1.70f, 1.65f, p.y);
    const f32 shrink = 0.085f * top_bevel + 0.030f * bot_bevel;
    const f32 block_2d = sd_round_rect_2d({p.x, p.z}, {0.60f - shrink * 0.7f, 0.26f - shrink * 0.7f}, 0.18f - shrink * 0.3f);
    const f32 block_y = std::max(1.65f - p.y, p.y - 2.24f);
    const f32 block = smax_poly(block_2d, block_y, 0.007f);
    return smin_poly(skirt, block, 0.028f);
}

template <typename SdfFn>
inline Vec3 sdf_grad_3d(const SdfFn& sdf, Vec3 p) noexcept {
    constexpr f32 e = 0.0012f;
    const f32 gx = sdf({p.x + e, p.y, p.z}) - sdf({p.x - e, p.y, p.z});
    const f32 gy = sdf({p.x, p.y + e, p.z}) - sdf({p.x, p.y - e, p.z});
    const f32 gz = sdf({p.x, p.y, p.z + e}) - sdf({p.x, p.y, p.z - e});
    const f32 l = std::sqrt(gx * gx + gy * gy + gz * gz);
    return (l > 1e-7f) ? Vec3{gx / l, gy / l, gz / l} : Vec3{0.0f, 1.0f, 0.0f};
}

// Curvature-weighted perimeter angle table so rounded corners get dense CAD vertices & flat sides stay clean
inline std::vector<f32> build_curvature_weighted_angles(int segs, f32 hx, f32 hz, f32 cr, f32 diag_bevel = 0.0f) {
    constexpr int kFine = 512;
    std::vector<Vec2> pts(kFine + 1);
    for (int i = 0; i <= kFine; ++i) {
        const f32 a = (static_cast<f32>(i) / static_cast<f32>(kFine)) * 2.0f * kPi;
        pts[i] = rounded_box_perimeter(a, hx, hz, cr, diag_bevel);
    }
    std::vector<f32> cum(kFine + 1, 0.0f);
    for (int i = 1; i <= kFine; ++i) {
        const Vec2 prev_t{pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y};
        const Vec2 next_t{pts[(i % kFine) + 1].x - pts[i].x, pts[(i % kFine) + 1].y - pts[i].y};
        const f32 ds = std::hypot(prev_t.x, prev_t.y);
        const f32 ln = std::hypot(next_t.x, next_t.y);
        f32 turn = 0.0f;
        if (ds > 1e-6f && ln > 1e-6f) {
            const f32 c = std::clamp((prev_t.x * next_t.x + prev_t.y * next_t.y) / (ds * ln), -1.0f, 1.0f);
            turn = std::acos(c);
        }
        cum[i] = cum[i - 1] + ds + 0.22f * turn;
    }
    const f32 total = cum[kFine];
    std::vector<f32> angles(static_cast<usize>(segs) + 1u);
    int cur = 0;
    for (int s = 0; s < segs; ++s) {
        const f32 target = (static_cast<f32>(s) / static_cast<f32>(segs)) * total;
        while (cur + 1 < kFine && cum[cur + 1] < target) ++cur;
        const f32 span = std::max(cum[cur + 1] - cum[cur], 1e-6f);
        const f32 frac = std::clamp((target - cum[cur]) / span, 0.0f, 1.0f);
        angles[s] = ((static_cast<f32>(cur) + frac) / static_cast<f32>(kFine)) * 2.0f * kPi;
    }
    angles[segs] = 2.0f * kPi;
    return angles;
}

// 2D Iso-Contour Meridian Tracer in the (r, y) half-plane along angle (dx, dz):
// Traces ANY horizontal overhang, concave smin fillet, vertical wall, or convex bevel with 100% uniform CAD quality!
template <typename SdfFn>
inline std::vector<Vec2> trace_sdf_meridian(const SdfFn& sdf, f32 dx, f32 dz,
                                            Vec2 start_ry, f32 y_stop, f32 r_stop,
                                            int max_steps = 1600, f32 ds = 0.0045f) {
    auto f2 = [&](f32 r, f32 y) noexcept -> f32 { return sdf({r * dx, y, r * dz}); };
    auto g2_mag = [&](f32 r, f32 y, f32& out_mag) noexcept -> Vec2 {
        constexpr f32 e = 0.0008f;
        const f32 gr = (f2(r + e, y) - f2(r - e, y)) / (2.0f * e);
        const f32 gy = (f2(r, y + e) - f2(r, y - e)) / (2.0f * e);
        const f32 l = std::hypot(gr, gy);
        out_mag = std::max(l, 0.25f);
        return (l > 1e-7f) ? Vec2{gr / l, gy / l} : Vec2{1.0f, 0.0f};
    };

    // Project starting point accurately onto f2(r, y) == 0 using true Newton step (val / |grad|)
    Vec2 p = start_ry;
    for (int it = 0; it < 10; ++it) {
        const f32 val = f2(p.x, p.y);
        f32 mag = 1.0f;
        const Vec2 g = g2_mag(p.x, p.y, mag);
        const f32 step_len = std::clamp(val / mag, -0.05f, 0.05f);
        p.x -= g.x * step_len;
        p.y -= g.y * step_len;
        if (p.x < 0.0f) p.x = 0.0f;
        if (std::abs(val) < 1e-6f) break;
    }

    std::vector<Vec2> poly;
    poly.reserve(static_cast<usize>(max_steps / 2));
    poly.push_back(p);

    for (int step = 0; step < max_steps; ++step) {
        f32 mag0 = 1.0f;
        const Vec2 g = g2_mag(p.x, p.y, mag0);
        // Outer tangent keeping interior (f < 0) on the left: (-gy, +gr)
        Vec2 t{-g.y, g.x};
        Vec2 next{p.x + t.x * ds, p.y + t.y * ds};
        // True Newton projection back onto zero level set (handles non-unit SDF gradients cleanly!)
        for (int it = 0; it < 6; ++it) {
            const f32 val = f2(next.x, next.y);
            f32 mag = 1.0f;
            const Vec2 gn = g2_mag(next.x, next.y, mag);
            const f32 step_len = std::clamp(val / mag, -0.02f, 0.02f);
            next.x -= gn.x * step_len;
            next.y -= gn.y * step_len;
            if (std::abs(val) < 1e-6f) break;
        }
        if (next.x <= r_stop && next.y >= y_stop) {
            // Interpolate exact stop crossing
            const f32 denom = std::max(p.x - next.x, 1e-6f);
            const f32 alpha = std::clamp((p.x - r_stop) / denom, 0.0f, 1.0f);
            poly.push_back({r_stop, lerp(p.y, next.y, alpha)});
            break;
        }
        if (next.x < 0.0f) {
            poly.push_back({0.0f, next.y});
            break;
        }
        poly.push_back(next);
        p = next;
    }
    return poly;
}

// Curvature-weighted arc-length resampler for a 2D (r, y) meridian polyline
inline std::vector<Vec2> resample_meridian(const std::vector<Vec2>& poly, int out_rings, f32 curv_weight = 0.08f) {
    std::vector<Vec2> out(static_cast<usize>(out_rings));
    if (poly.size() < 2u) {
        const Vec2 p = poly.empty() ? Vec2{0.0f, 0.0f} : poly[0];
        for (auto& v : out) v = p;
        return out;
    }
    const usize n = poly.size();
    std::vector<f32> cum(n, 0.0f);
    for (usize i = 1; i < n; ++i) {
        const Vec2 d0{poly[i].x - poly[i - 1].x, poly[i].y - poly[i - 1].y};
        const f32 ds = std::hypot(d0.x, d0.y);
        f32 turn = 0.0f;
        if (i + 1 < n) {
            const Vec2 d1{poly[i + 1].x - poly[i].x, poly[i + 1].y - poly[i].y};
            const f32 l1 = std::hypot(d1.x, d1.y);
            if (ds > 1e-6f && l1 > 1e-6f) {
                const f32 c = std::clamp((d0.x * d1.x + d0.y * d1.y) / (ds * l1), -1.0f, 1.0f);
                turn = std::acos(c);
            }
        }
        cum[i] = cum[i - 1] + ds + curv_weight * turn;
    }
    const f32 total = std::max(cum.back(), 1e-6f);
    usize cur = 0;
    for (int ri = 0; ri < out_rings; ++ri) {
        const f32 target = (static_cast<f32>(ri) / static_cast<f32>(std::max(1, out_rings - 1))) * total;
        while (cur + 1 < n - 1 && cum[cur + 1] < target) ++cur;
        const f32 span = std::max(cum[cur + 1] - cum[cur], 1e-6f);
        const f32 frac = std::clamp((target - cum[cur]) / span, 0.0f, 1.0f);
        out[static_cast<usize>(ri)] = {lerp(poly[cur].x, poly[cur + 1].x, frac),
                                       lerp(poly[cur].y, poly[cur + 1].y, frac)};
    }
    return out;
}

// Slice a traced (r, y) meridian between y_lo and y_hi (monotonic around transitions) with exact boundary interpolation
inline std::vector<Vec2> slice_meridian_y(const std::vector<Vec2>& poly, f32 y_lo, f32 y_hi) {
    std::vector<Vec2> seg;
    if (poly.size() < 2u) return seg;
    for (usize i = 0; i + 1 < poly.size(); ++i) {
        const Vec2 a = poly[i];
        const Vec2 b = poly[i + 1];
        const bool a_in = (a.y >= y_lo && a.y <= y_hi);
        const bool b_in = (b.y >= y_lo && b.y <= y_hi);
        if (a_in) {
            if (seg.empty()) seg.push_back(a);
            if (b_in) {
                seg.push_back(b);
            } else {
                const f32 yb = (b.y > y_hi) ? y_hi : y_lo;
                const f32 t = std::clamp((yb - a.y) / ((b.y - a.y) + ((b.y >= a.y) ? 1e-6f : -1e-6f)), 0.0f, 1.0f);
                seg.push_back({lerp(a.x, b.x, t), yb});
            }
        } else if (b_in) {
            const f32 ya = (a.y < y_lo) ? y_lo : y_hi;
            const f32 t = std::clamp((ya - a.y) / ((b.y - a.y) + ((b.y >= a.y) ? 1e-6f : -1e-6f)), 0.0f, 1.0f);
            seg.push_back({lerp(a.x, b.x, t), ya});
            seg.push_back(b);
        } else if ((a.y < y_lo && b.y > y_hi) || (a.y > y_hi && b.y < y_lo)) {
            const f32 t0 = (y_lo - a.y) / (b.y - a.y);
            const f32 t1 = (y_hi - a.y) / (b.y - a.y);
            seg.push_back({lerp(a.x, b.x, std::min(t0, t1)), (t0 < t1) ? y_lo : y_hi});
            seg.push_back({lerp(a.x, b.x, std::max(t0, t1)), (t0 < t1) ? y_hi : y_lo});
        }
    }
    return seg;
}

// Build a watertight CAD mesh from a ring grid [ring][angle] with analytical SDF normals
template <typename SdfFn>
inline void append_meridian_grid(nova::renderer::MeshData& m,
                                 const std::vector<f32>& angles,
                                 const std::vector<std::vector<Vec2>>& meridians, // [angle_idx][ring_idx] = (r, y)
                                 const SdfFn& sdf, bool invert, const Vec4& vcol) {
    const int segs = static_cast<int>(angles.size()) - 1;
    const int nrings = static_cast<int>(meridians[0].size());
    const u32 base_v = static_cast<u32>(m.vertices.size());

    for (int ri = 0; ri < nrings; ++ri) {
        const f32 v_coord = static_cast<f32>(ri) / static_cast<f32>(std::max(1, nrings - 1));
        for (int si = 0; si <= segs; ++si) {
            const int s_wrap = (si == segs) ? 0 : si;
            const f32 ang = angles[static_cast<usize>(s_wrap)];
            const f32 dx = std::cos(ang);
            const f32 dz = std::sin(ang);
            const Vec2 ry = meridians[static_cast<usize>(s_wrap)][static_cast<usize>(ri)];
            const Vec3 pos{ry.x * dx, ry.y, ry.x * dz};
            Vec3 nrm = sdf_grad_3d(sdf, pos);
            if (invert) nrm = nrm * -1.0f;
            const Vec3 tang = normalize(Vec3{-dz, 0.0f, dx});
            const f32 u_coord = static_cast<f32>(si) / static_cast<f32>(segs);
            m.vertices.push_back({pos, nrm, vcol, {u_coord, v_coord}, {tang.x, tang.y, tang.z, -1.0f}});
        }
    }
    const u32 stride = static_cast<u32>(segs + 1);
    for (int ri = 0; ri + 1 < nrings; ++ri) {
        for (int si = 0; si < segs; ++si) {
            const u32 a = base_v + static_cast<u32>(ri) * stride + static_cast<u32>(si);
            const u32 b = a + 1u;
            const u32 c = a + stride;
            const u32 d = c + 1u;
            // Perimeter angle (cos, sin) runs CW viewed from +Y, so (a,d,b) / (a,c,d) faces OUTWARD
            if (!invert) {
                m.indices.insert(m.indices.end(), {a, d, b, a, c, d});
            } else {
                m.indices.insert(m.indices.end(), {a, b, d, a, d, c});
            }
        }
    }
}

// 1. CAD-Grade Double-Walled Crystal Glass Bottle (Exact SDF dOuter + dCav + Analytical Normals!)
inline nova::renderer::MeshData make_rose_bottle_glass() {
    nova::renderer::MeshData m;
    const Vec4 glass_col = nova::renderer::material_color(nova::renderer::Material::Glass, {0.98f, 0.99f, 1.0f});

    // Outer flacon: exact sdf_rose_outer iso-contour (160 curvature-weighted perimeter segs x 88 smooth meridian rings)
    {
        constexpr int kSegs = 160;
        constexpr int kRings = 88;
        const auto angles = build_curvature_weighted_angles(kSegs, 0.71f, 0.37f, 0.13f, 0.89f);
        std::vector<std::vector<Vec2>> merids(kSegs);
        for (int si = 0; si < kSegs; ++si) {
            const f32 dx = std::cos(angles[si]);
            const f32 dz = std::sin(angles[si]);
            auto poly = trace_sdf_meridian(sdf_rose_outer, dx, dz, {0.002f, -1.130f}, 1.33f, 0.002f, 1800, 0.0040f);
            // Clamp exact poles so bottom/top fans close cleanly at r=0
            if (!poly.empty()) {
                poly.front().x = 0.0f;
                poly.back().x = 0.0f;
            }
            merids[si] = resample_meridian(poly, kRings, 0.11f);
        }
        append_meridian_grid(m, angles, merids, sdf_rose_outer, false, glass_col);
    }

    // Inner crystal cavity: exact sdf_rose_cavity iso-contour (112 perimeter segs x 56 meridian rings, inward normals)
    {
        constexpr int kSegs = 112;
        constexpr int kRings = 56;
        const auto angles = build_curvature_weighted_angles(kSegs, 0.57f, 0.27f, 0.12f, 0.0f);
        std::vector<std::vector<Vec2>> merids(kSegs);
        for (int si = 0; si < kSegs; ++si) {
            const f32 dx = std::cos(angles[si]);
            const f32 dz = std::sin(angles[si]);
            auto poly = trace_sdf_meridian(sdf_rose_cavity, dx, dz, {0.002f, -0.820f}, 0.90f, 0.002f, 1200, 0.0040f);
            if (!poly.empty()) {
                poly.front().x = 0.0f;
                poly.back().x = 0.0f;
            }
            merids[si] = resample_meridian(poly, kRings, 0.10f);
        }
        append_meridian_grid(m, angles, merids, sdf_rose_cavity, true, glass_col);
    }

    return m;
}

// 2. Dynamic Sloshing Perfume Liquid Mesh (Fixed Topology for Zero-Alloc GPU update_vertices!)
struct RoseLiquidMeshBuilder {
    static constexpr int kPerimSegs = 48;
    static constexpr int kSideRings = 10;
    static constexpr int kCapRings = 7;

    static void fill_vertices(const RosePhysics& phys, std::vector<nova::renderer::Vertex>& verts,
                              std::vector<u32>* out_indices = nullptr) {
        const Vec4 liq_col = nova::renderer::material_color(nova::renderer::Material::Liquid, {0.96f, 0.42f, 0.64f});
        verts.clear();
        const int stride = kPerimSegs + 1;
        const f32 y_bot = -0.808f;

        // Precompute perimeter contour & exact outward perpendicular normals of inner cavity
        std::vector<Vec2> rim(stride);
        std::vector<Vec2> rim_n(stride);
        for (int si = 0; si <= kPerimSegs; ++si) {
            const f32 ang = (static_cast<f32>(si) / static_cast<f32>(kPerimSegs)) * 2.0f * kPi;
            rim[si] = rounded_box_perimeter(ang, 0.555f, 0.258f, 0.115f, 0.0f);
        }
        for (int si = 0; si <= kPerimSegs; ++si) {
            const int sm = (si == 0) ? (kPerimSegs - 1) : (si - 1);
            const int sp = (si == kPerimSegs) ? 1 : (si + 1);
            const f32 tx = rim[sp].x - rim[sm].x;
            const f32 tz = rim[sp].y - rim[sm].y;
            // Tangent goes CW from +Y, so outward normal is (+tz, -tx)
            f32 nx = tz;
            f32 nz = -tx;
            const f32 nl = std::hypot(nx, nz);
            if (nl > 1e-6f) { nx /= nl; nz /= nl; }
            // Guarantee outward orientation
            if (nx * rim[si].x + nz * rim[si].y < 0.0f) { nx = -nx; nz = -nz; }
            rim_n[si] = {nx, nz};
        }

        // Bottom center + side rings up to live surface_y_at(x, z, 0)
        const u32 bot_center_idx = 0u;
        verts.push_back({{0.0f, y_bot, 0.0f}, {0.0f, -1.0f, 0.0f}, liq_col, {0.5f, 0.5f}, {1, 0, 0, -1}});

        const u32 side_base = static_cast<u32>(verts.size());
        for (int ri = 0; ri < kSideRings; ++ri) {
            const f32 t = static_cast<f32>(ri) / static_cast<f32>(kSideRings - 1);
            for (int si = 0; si <= kPerimSegs; ++si) {
                const f32 y_top = phys.surface_y_at(rim[si].x, rim[si].y, 0.0f);
                const f32 y = lerp(y_bot, std::max(y_bot + 0.02f, y_top), t);
                const f32 arch = sst(0.62f, 0.96f, y);
                const f32 sc_x = 1.0f - 0.14f * arch;
                const f32 sc_z = 1.0f - 0.16f * arch;
                const f32 bot_round = sst(-0.81f, -0.69f, y);
                const f32 br = lerp(0.84f, 1.0f, bot_round);
                const Vec3 pos{rim[si].x * sc_x * br, y, rim[si].y * sc_z * br};
                const Vec3 nrm = normalize(Vec3{rim_n[si].x, (ri == 0 ? -0.35f : 0.0f), rim_n[si].y});
                verts.push_back({pos, nrm, liq_col, {static_cast<f32>(si) / kPerimSegs, t}, {1, 0, 0, -1}});
            }
        }

        // Top wavy free-surface cap (concentric rings from rim -> center, with meniscus & ripples!)
        const u32 cap_base = static_cast<u32>(verts.size());
        for (int cr = 0; cr < kCapRings; ++cr) {
            const f32 frac = 1.0f - static_cast<f32>(cr) / static_cast<f32>(kCapRings);
            for (int si = 0; si <= kPerimSegs; ++si) {
                const f32 x0 = rim[si].x * frac;
                const f32 z0 = rim[si].y * frac;
                const f32 wall_dist = (1.0f - frac) * 0.36f;
                const f32 y0 = phys.surface_y_at(x0, z0, wall_dist);
                const f32 arch = sst(0.62f, 0.96f, y0);
                const f32 px = x0 * (1.0f - 0.14f * arch);
                const f32 pz = z0 * (1.0f - 0.16f * arch);
                const f32 eps = 0.025f;
                const f32 hx0 = phys.surface_y_at(px - eps, pz, wall_dist);
                const f32 hx1 = phys.surface_y_at(px + eps, pz, wall_dist);
                const f32 hz0 = phys.surface_y_at(px, pz - eps, wall_dist);
                const f32 hz1 = phys.surface_y_at(px, pz + eps, wall_dist);
                const Vec3 nrm = normalize(Vec3{hx0 - hx1, 2.0f * eps, hz0 - hz1});
                verts.push_back({{px, y0, pz}, nrm, liq_col, {0.5f + px * 0.6f, 0.5f + pz * 0.6f}, {1, 0, 0, -1}});
            }
        }
        const u32 top_center_idx = static_cast<u32>(verts.size());
        {
            const f32 yc = phys.surface_y_at(0.0f, 0.0f, 0.35f);
            verts.push_back({{0.0f, yc, 0.0f}, normalize(phys.n), liq_col, {0.5f, 0.5f}, {1, 0, 0, -1}});
        }

        if (out_indices) {
            out_indices->clear();
            // Bottom fan (downward -Y normal)
            for (int si = 0; si < kPerimSegs; ++si) {
                out_indices->insert(out_indices->end(), {bot_center_idx, side_base + static_cast<u32>(si), side_base + static_cast<u32>(si + 1)});
            }
            // Side quads (outward normals matching CW (cos, sin) perimeter)
            for (int ri = 0; ri + 1 < kSideRings; ++ri) {
                for (int si = 0; si < kPerimSegs; ++si) {
                    const u32 a = side_base + static_cast<u32>(ri * stride + si);
                    const u32 b = a + 1u;
                    const u32 c = a + static_cast<u32>(stride);
                    const u32 d = c + 1u;
                    out_indices->insert(out_indices->end(), {a, d, b, a, c, d});
                }
            }
            // Top cap concentric quads (upward +Y normal)
            for (int cr = 0; cr + 1 < kCapRings; ++cr) {
                for (int si = 0; si < kPerimSegs; ++si) {
                    const u32 a = cap_base + static_cast<u32>(cr * stride + si);
                    const u32 b = a + 1u;
                    const u32 c = a + static_cast<u32>(stride);
                    const u32 d = c + 1u;
                    out_indices->insert(out_indices->end(), {a, d, b, a, c, d});
                }
            }
            // Innermost cap fan (upward +Y normal)
            const u32 inner_ring = cap_base + static_cast<u32>((kCapRings - 1) * stride);
            for (int si = 0; si < kPerimSegs; ++si) {
                out_indices->insert(out_indices->end(), {inner_ring + static_cast<u32>(si + 1), inner_ring + static_cast<u32>(si), top_center_idx});
            }
        }
    }
};

// 3. Curved Crystal Dip Tube (dTube)
inline nova::renderer::MeshData make_rose_dip_tube() {
    nova::renderer::MeshData m;
    const Vec4 col = nova::renderer::material_color(nova::renderer::Material::Glass, {0.96f, 0.96f, 1.0f});
    constexpr int kSteps = 28;
    constexpr int kSegs = 12;
    constexpr f32 kRad = 0.022f;
    for (int i = 0; i <= kSteps; ++i) {
        const f32 frac = static_cast<f32>(i) / static_cast<f32>(kSteps);
        const f32 y = lerp(-0.80f, 1.30f, frac);
        const f32 t = std::clamp((1.28f - y) / 2.08f, 0.0f, 1.0f);
        const Vec3 center{0.32f * t * t, y, 0.06f * t * t};
        for (int s = 0; s <= kSegs; ++s) {
            const f32 ang = (static_cast<f32>(s) / kSegs) * 2.0f * kPi;
            const Vec3 nrm{std::cos(ang), 0.0f, std::sin(ang)};
            m.vertices.push_back({center + nrm * kRad, nrm, col, {static_cast<f32>(s) / kSegs, frac}, {-nrm.z, 0.0f, nrm.x, -1.0f}});
        }
    }
    const u32 stride = kSegs + 1;
    for (int i = 0; i < kSteps; ++i) {
        for (int s = 0; s < kSegs; ++s) {
            const u32 a = static_cast<u32>(i) * stride + static_cast<u32>(s);
            const u32 b = a + 1u;
            const u32 c = a + stride;
            const u32 d = c + 1u;
            m.indices.insert(m.indices.end(), {a, d, b, a, c, d});
        }
    }
    return m;
}

// 4. CAD-Grade Gunmetal Collar (Exact sdf_rose_collar iso-contour, seated flush on glass shoulder y=1.122..1.422!)
inline nova::renderer::MeshData make_rose_collar() {
    nova::renderer::MeshData m;
    const Vec4 col{1.0f, 1.0f, 1.0f, 0.0f};
    constexpr int kSegs = 96;
    constexpr int kRings = 32;
    std::vector<f32> angles(kSegs + 1);
    for (int s = 0; s <= kSegs; ++s) angles[s] = (static_cast<f32>(s) / static_cast<f32>(kSegs)) * 2.0f * kPi;

    // Collar is axially symmetric -> trace 1 exact meridian and revolve cleanly!
    auto poly = trace_sdf_meridian(sdf_rose_collar, 1.0f, 0.0f, {0.002f, 1.122f}, 1.415f, 0.002f, 800, 0.003f);
    if (!poly.empty()) {
        poly.front().x = 0.0f;
        poly.back().x = 0.0f;
    }
    const auto resampled = resample_meridian(poly, kRings, 0.09f);
    std::vector<std::vector<Vec2>> merids(kSegs, resampled);
    append_meridian_grid(m, angles, merids, sdf_rose_collar, false, col);
    return m;
}

// 5. CAD-Grade Silver Spray Atomizer + Recessed Nozzle Bezel (revealed when cap lifts!)
inline nova::renderer::MeshData make_rose_atomizer() {
    nova::renderer::MeshData m;
    const Vec4 col{1.0f, 1.0f, 1.0f, 0.0f};
    auto sdf_atom = [](Vec3 p) noexcept -> f32 {
        const f32 base = sd_capped_cyl_3d(p - Vec3{0.0f, 1.48f, 0.0f}, 0.085f, 0.155f) - 0.005f;
        const f32 head = sd_capped_cyl_3d(p - Vec3{0.0f, 1.655f, 0.0f}, 0.145f, 0.175f) - 0.007f;
        return smin_poly(base, head, 0.008f);
    };
    constexpr int kSegs = 72;
    constexpr int kRings = 32;
    std::vector<f32> angles(kSegs + 1);
    for (int s = 0; s <= kSegs; ++s) angles[s] = (static_cast<f32>(s) / static_cast<f32>(kSegs)) * 2.0f * kPi;
    auto poly = trace_sdf_meridian(sdf_atom, 1.0f, 0.0f, {0.002f, 1.390f}, 1.795f, 0.002f, 800, 0.003f);
    if (!poly.empty()) {
        poly.front().x = 0.0f;
        poly.back().x = 0.0f;
    }
    const auto resampled = resample_meridian(poly, kRings, 0.09f);
    std::vector<std::vector<Vec2>> merids(kSegs, resampled);
    append_meridian_grid(m, angles, merids, sdf_atom, false, col);
    return m;
}

// Shared unified exact SDF cap meridian helper (guarantees ZERO seam / ZERO gap between Skirt, Chrome Bevels & Knurl!)
struct RoseCapMeridians {
    static constexpr int kSegs = 128;
    static constexpr f32 kYSkirtEnd   = 1.664f; // above smin underside overhang (1.650), right on ascending lower bevel!
    static constexpr f32 kYKnurlStart = 1.692f;
    static constexpr f32 kYKnurlEnd   = 2.126f;

    std::vector<f32> angles;
    std::vector<std::vector<Vec2>> full_polys;

    static RoseCapMeridians build() {
        RoseCapMeridians rc;
        rc.angles = build_curvature_weighted_angles(kSegs, 0.60f, 0.26f, 0.18f, 0.0f);
        rc.full_polys.resize(kSegs);
        for (int si = 0; si < kSegs; ++si) {
            const f32 dx = std::cos(rc.angles[si]);
            const f32 dz = std::sin(rc.angles[si]);
            // Start cleanly on the solid closed bottom of the cap skirt (y = 1.380) and march ALL the way over the top!
            auto poly = trace_sdf_meridian(sdf_rose_cap, dx, dz, {0.002f, 1.380f}, 2.225f, 0.002f, 1800, 0.0040f);
            if (!poly.empty()) {
                poly.front().x = 0.0f;
                poly.back().x = 0.0f;
            }
            rc.full_polys[si] = std::move(poly);
        }
        return rc;
    }

    // Extract monotonic curve slice between index where y first crosses y0 ascending -> y first crosses y1 ascending
    static std::vector<Vec2> extract_band(const std::vector<Vec2>& poly, f32 y0, f32 y1, bool from_start = false) {
        std::vector<Vec2> out;
        if (poly.size() < 2u) return out;
        bool started = from_start;
        if (started) out.push_back(poly[0]);
        for (usize i = 0; i + 1 < poly.size(); ++i) {
            const Vec2 a = poly[i];
            const Vec2 b = poly[i + 1];
            if (!started) {
                if (a.y <= y0 && b.y >= y0 && b.y > a.y + 1e-6f) {
                    const f32 t = std::clamp((y0 - a.y) / (b.y - a.y), 0.0f, 1.0f);
                    out.push_back({lerp(a.x, b.x, t), y0});
                    started = true;
                } else {
                    continue;
                }
            }
            if (b.y >= y1 && a.y < y1 && b.y > a.y + 1e-6f) {
                const f32 t = std::clamp((y1 - a.y) / (b.y - a.y), 0.0f, 1.0f);
                out.push_back({lerp(a.x, b.x, t), y1});
                break;
            }
            out.push_back(b);
        }
        return out;
    }
};

// 6a. Gunmetal Cap Skirt + Solid CNC Bottom + Smooth smin(0.028) Underside Overhang Bridge (100% WATERTIGHT!)
inline nova::renderer::MeshData make_rose_cap_skirt() {
    nova::renderer::MeshData m;
    const Vec4 col{1.0f, 1.0f, 1.0f, 0.0f};
    const auto rc = RoseCapMeridians::build();
    constexpr int kRings = 44;
    std::vector<std::vector<Vec2>> merids(RoseCapMeridians::kSegs);
    for (int si = 0; si < RoseCapMeridians::kSegs; ++si) {
        const auto seg = RoseCapMeridians::extract_band(rc.full_polys[si], 0.0f, RoseCapMeridians::kYSkirtEnd, true);
        merids[si] = resample_meridian(seg, kRings, 0.12f);
    }
    append_meridian_grid(m, rc.angles, merids, sdf_rose_cap, false, col);
    return m;
}

// 6b. Diamond-Knurled Mid-Band (128 CAD perimeter segs + true cumulative arc-length UVs -> zero corner stretching!)
inline nova::renderer::MeshData make_rose_cap_knurl() {
    nova::renderer::MeshData m;
    const Vec4 col{1.0f, 1.0f, 1.0f, 0.0f};
    const auto rc = RoseCapMeridians::build();
    constexpr int kRings = 12;
    std::vector<std::vector<Vec2>> merids(RoseCapMeridians::kSegs);
    for (int si = 0; si < RoseCapMeridians::kSegs; ++si) {
        const auto seg = RoseCapMeridians::extract_band(rc.full_polys[si], RoseCapMeridians::kYKnurlStart, RoseCapMeridians::kYKnurlEnd, false);
        merids[si] = resample_meridian(seg, kRings, 0.04f);
    }
    append_meridian_grid(m, rc.angles, merids, sdf_rose_cap, false, col);

    // Compute exact cumulative arc-length perimeter U so diamond facets are 100% uniform on flat walls AND rounded corners!
    const u32 stride = static_cast<u32>(RoseCapMeridians::kSegs + 1);
    const u32 mid_row = static_cast<u32>(kRings / 2) * stride;
    std::vector<f32> perim_u(stride, 0.0f);
    for (u32 si = 1; si < stride; ++si) {
        const Vec3 p0 = m.vertices[mid_row + si - 1u].position;
        const Vec3 p1 = m.vertices[mid_row + si].position;
        perim_u[si] = perim_u[si - 1u] + std::hypot(p1.x - p0.x, p1.z - p0.z);
    }
    const f32 total_p = std::max(perim_u.back(), 1e-5f);
    for (int ri = 0; ri < kRings; ++ri) {
        const f32 v_coord = (static_cast<f32>(ri) / static_cast<f32>(kRings - 1)) * 4.0f;
        for (u32 si = 0; si < stride; ++si) {
            m.vertices[static_cast<u32>(ri) * stride + si].uv = {(perim_u[si] / total_p) * 12.0f, v_coord};
        }
    }
    return m;
}

// 6c. Mirror Chrome Lower & Upper Bevel Frames + Precision Recessed Medallion Bezel
inline nova::renderer::MeshData make_rose_cap_bevel() {
    nova::renderer::MeshData m;
    const Vec4 col{1.0f, 1.0f, 1.0f, 0.0f};
    const auto rc = RoseCapMeridians::build();

    // Lower chrome collar bevel: shares EXACT boundary rings with skirt (1.664) and knurl (1.692)!
    {
        constexpr int kRings = 10;
        std::vector<std::vector<Vec2>> merids(RoseCapMeridians::kSegs);
        for (int si = 0; si < RoseCapMeridians::kSegs; ++si) {
            const auto seg = RoseCapMeridians::extract_band(rc.full_polys[si], RoseCapMeridians::kYSkirtEnd, RoseCapMeridians::kYKnurlStart, false);
            merids[si] = resample_meridian(seg, kRings, 0.06f);
        }
        append_meridian_grid(m, rc.angles, merids, sdf_rose_cap, false, col);
    }

    // Upper chrome bevel frame: shares EXACT boundary ring with knurl (2.126), sweeps smoothly over top chamfer to medallion bezel!
    {
        constexpr int kRings = 24;
        std::vector<std::vector<Vec2>> merids(RoseCapMeridians::kSegs);
        for (int si = 0; si < RoseCapMeridians::kSegs; ++si) {
            const f32 dx = std::cos(rc.angles[si]);
            const f32 dz = std::sin(rc.angles[si]);
            const Vec2 med_rim = rounded_box_perimeter(rc.angles[si], 0.452f, 0.172f, 0.130f, 0.0f);
            const f32 r_med = std::hypot(med_rim.x, med_rim.y);

            const auto& poly = rc.full_polys[si];
            std::vector<Vec2> seg;
            bool started = false;
            for (usize i = 0; i + 1 < poly.size(); ++i) {
                const Vec2 a = poly[i];
                const Vec2 b = poly[i + 1];
                if (!started) {
                    if (a.y <= RoseCapMeridians::kYKnurlEnd && b.y >= RoseCapMeridians::kYKnurlEnd && b.y > a.y + 1e-6f) {
                        const f32 t = std::clamp((RoseCapMeridians::kYKnurlEnd - a.y) / (b.y - a.y), 0.0f, 1.0f);
                        seg.push_back({lerp(a.x, b.x, t), RoseCapMeridians::kYKnurlEnd});
                        started = true;
                    } else {
                        continue;
                    }
                }
                if (b.y > 2.225f && b.x <= r_med && a.x > r_med) {
                    const f32 t = std::clamp((a.x - r_med) / std::max(a.x - b.x, 1e-6f), 0.0f, 1.0f);
                    const f32 y_lip = lerp(a.y, b.y, t);
                    seg.push_back({r_med, y_lip});
                    // Crisp recessed step down into medallion pocket (y_lip -> y_lip - 0.010)
                    seg.push_back({r_med, y_lip - 0.005f});
                    seg.push_back({r_med, y_lip - 0.011f});
                    break;
                }
                seg.push_back(b);
            }
            (void)dx; (void)dz;
            merids[si] = resample_meridian(seg, kRings, 0.10f);
        }
        append_meridian_grid(m, rc.angles, merids, sdf_rose_cap, false, col);
    }
    return m;
}

// 6d. Recessed Top Crown-M Logo Medallion (seated flush inside chrome bezel pocket!)
inline nova::renderer::MeshData make_rose_cap_medallion() {
    nova::renderer::MeshData m;
    const Vec4 col{1.0f, 1.0f, 1.0f, 0.0f};
    const f32 y = 2.231f;
    constexpr int kSegs = 96;
    const auto angles = build_curvature_weighted_angles(kSegs, 0.456f, 0.176f, 0.132f, 0.0f);
    m.vertices.push_back({{0.0f, y, 0.0f}, {0.0f, 1.0f, 0.0f}, col, {0.5f, 0.5f}, {1.0f, 0.0f, 0.0f, -1.0f}});
    for (int s = 0; s <= kSegs; ++s) {
        const Vec2 xz = rounded_box_perimeter(angles[s], 0.456f, 0.176f, 0.132f, 0.0f);
        // Map top medallion coordinates directly to logoSDF domain [-0.30..+0.30]
        const f32 u = 0.5f + xz.x / 1.18f;
        const f32 v = 0.5f - xz.y / 0.62f;
        m.vertices.push_back({{xz.x, y, xz.y}, {0.0f, 1.0f, 0.0f}, col, {u, v}, {1.0f, 0.0f, 0.0f, -1.0f}});
    }
    for (int s = 0; s < kSegs; ++s) {
        m.indices.insert(m.indices.end(), {0u, static_cast<u32>(s + 2), static_cast<u32>(s + 1)});
    }
    return m;
}

// 7. Front Embossed Glass Label Quad ("ROSE / De mai") — tight 1.5mm clearance, poised couture lower-center proportions
inline nova::renderer::MeshData make_rose_front_label() {
    nova::renderer::MeshData m;
    const Vec4 col{1.0f, 1.0f, 1.0f, 0.0f};
    const f32 z = 0.5015f; // sits +1.5mm outside outer glass front wall (0.37 + 0.13 = 0.50)
    const f32 x0 = -0.42f, x1 = 0.42f;
    const f32 y0 = -0.58f, y1 = 0.26f;
    m.vertices = {
        {{x0, y0, z}, {0, 0, 1}, col, {0.0f, 1.0f}, {1, 0, 0, -1}},
        {{x1, y0, z}, {0, 0, 1}, col, {1.0f, 1.0f}, {1, 0, 0, -1}},
        {{x1, y1, z}, {0, 0, 1}, col, {1.0f, 0.0f}, {1, 0, 0, -1}},
        {{x0, y1, z}, {0, 0, 1}, col, {0.0f, 0.0f}, {1, 0, 0, -1}},
    };
    m.indices = {0, 1, 2, 0, 2, 3};
    return m;
}

// 8. Rising 3D Micro-Bubbles Dynamic Mesh inside the Perfume Liquid (Fixed Topology!)
struct RoseBubblesMeshBuilder {
    static constexpr int kBubbleCount = 24;

    static void fill_vertices(const RosePhysics& phys, std::vector<nova::renderer::Vertex>& verts,
                              std::vector<u32>* out_indices = nullptr) {
        const Vec4 bub_col = nova::renderer::material_color(nova::renderer::Material::Glass, {1.0f, 0.94f, 0.98f});
        verts.clear();
        if (out_indices) out_indices->clear();

        // Low-poly octahedron per micro-bubble (6 verts, 8 tris * 24 = 192 tris total)
        static constexpr Vec3 kOctPos[6] = {
            {0, 1, 0}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}, {0, 0, -1}, {0, -1, 0}
        };
        static constexpr u32 kOctIdx[24] = {
            0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 1,
            5, 2, 1, 5, 3, 2, 5, 4, 3, 5, 1, 4
        };

        auto h31 = [](u32 id) noexcept -> f32 {
            u32 h = id * 374761393u + 668265263u;
            h = (h ^ (h >> 13u)) * 1274126177u;
            return static_cast<f32>((h ^ (h >> 16u)) & 0xFFFFu) / 65535.0f;
        };

        for (int bi = 0; bi < kBubbleCount; ++bi) {
            const u32 id = static_cast<u32>(bi + 17);
            const f32 hs = h31(id * 3u + 1u);
            const f32 ht = h31(id * 3u + 2u);
            const f32 bx = (h31(id * 5u + 3u) - 0.5f) * 0.92f;
            const f32 bz = (h31(id * 5u + 4u) - 0.5f) * 0.36f;
            const f32 y_span = 1.45f;
            const f32 by_raw = -0.76f + std::fmod(h31(id * 7u) * y_span + phys.bub_off.y * (0.65f + 0.55f * hs), y_span);
            const f32 surf_y = phys.surface_y_at(bx, bz, 0.15f) - 0.04f;
            const f32 fade = sst(0.0f, 0.12f, surf_y - by_raw) * sst(ht * 0.72f, ht * 0.72f + 0.18f, phys.bub_e);
            const f32 rad = (0.014f + 0.024f * hs * hs) * fade;
            const Vec3 ctr{
                bx + 0.012f * std::sin(phys.time * (2.5f + 3.5f * hs) + static_cast<f32>(bi)),
                std::min(by_raw, surf_y),
                bz + 0.010f * std::cos(phys.time * (2.1f + 2.8f * ht) + static_cast<f32>(bi) * 1.7f)
            };

            const u32 base = static_cast<u32>(verts.size());
            for (int k = 0; k < 6; ++k) {
                verts.push_back({ctr + kOctPos[k] * rad, kOctPos[k], bub_col, {0.5f, 0.5f}, {1, 0, 0, -1}});
            }
            if (out_indices) {
                for (u32 idx : kOctIdx) out_indices->push_back(base + idx);
            }
        }
    }
};

// 9. Luxury Studio Cyclorama Sweep (Curved Seamless Floor-to-Wall Backdrop)
inline nova::renderer::MeshData make_studio_cyclorama(f32 width = 160.0f, f32 floor_len = 44.0f,
                                                      f32 curve_r = 6.5f, f32 wall_h = 44.0f) {
    nova::renderer::MeshData m;
    const Vec4 col{1.0f, 1.0f, 1.0f, 0.0f};
    std::vector<std::pair<Vec2, Vec2>> prof; // (y, z) + (ny, nz)
    // Seamless infinite studio floor from z = +24m back to z = -7.5m before sweeping up
    const f32 z_front = floor_len * 0.55f;
    const f32 z_curve = -7.5f;
    for (int i = 0; i <= 6; ++i) {
        const f32 t = static_cast<f32>(i) / 6.0f;
        prof.push_back({{0.0f, lerp(z_front, z_curve, t)}, {1.0f, 0.0f}});
    }
    // Smooth 90-degree cyclorama sweep curve
    for (int i = 1; i <= 14; ++i) {
        const f32 ang = (static_cast<f32>(i) / 14.0f) * (kPi * 0.5f);
        const f32 y = curve_r * (1.0f - std::cos(ang));
        const f32 z = z_curve - curve_r * std::sin(ang);
        prof.push_back({{y, z}, {std::cos(ang), std::sin(ang)}});
    }
    // Vertical seamless back wall
    const f32 z_back = z_curve - curve_r;
    for (int i = 1; i <= 6; ++i) {
        const f32 t = static_cast<f32>(i) / 6.0f;
        prof.push_back({{lerp(curve_r, curve_r + wall_h, t), z_back}, {0.0f, 1.0f}});
    }

    constexpr int kXSegs = 20;
    const int n_prof = static_cast<int>(prof.size());
    for (int pi = 0; pi < n_prof; ++pi) {
        const f32 v_coord = static_cast<f32>(pi) / static_cast<f32>(n_prof - 1);
        const Vec2 yz = prof[pi].first;
        const Vec2 nyz = prof[pi].second;
        for (int xi = 0; xi <= kXSegs; ++xi) {
            const f32 u = static_cast<f32>(xi) / static_cast<f32>(kXSegs);
            const f32 x = lerp(-width * 0.5f, width * 0.5f, u);
            m.vertices.push_back({{x, yz.x, yz.y}, {0.0f, nyz.x, nyz.y}, col, {u, v_coord}, {1, 0, 0, -1}});
        }
    }
    const u32 stride = kXSegs + 1;
    for (int pi = 0; pi + 1 < n_prof; ++pi) {
        for (int xi = 0; xi < kXSegs; ++xi) {
            const u32 a = static_cast<u32>(pi) * stride + static_cast<u32>(xi);
            const u32 b = a + 1u;
            const u32 c = a + stride;
            const u32 d = c + 1u;
            m.indices.insert(m.indices.end(), {a, b, d, a, d, c});
        }
    }
    return m;
}

// ---- Procedural OpenPBR Texture Generators (No external files needed!) ----
inline u8 f_to_u8(f32 v) noexcept {
    return static_cast<u8>(std::clamp(std::lround(v * 255.0f), 0L, 255L));
}

inline void write_rgba(std::vector<u8>& px, u32 w, u32 x, u32 y, u8 r, u8 g, u8 b, u8 a = 255) noexcept {
    const usize o = (static_cast<usize>(y) * w + x) * 4u;
    px[o + 0] = r; px[o + 1] = g; px[o + 2] = b; px[o + 3] = a;
}

// Procedural Diamond-Knurl PBR texture set (512x128: BaseColor + Normal + MetallicRoughness)
struct ProceduralPbrSet {
    nova::renderer::ImageData base_color;
    nova::renderer::ImageData normal;
    nova::renderer::ImageData metallic_roughness;
};

inline ProceduralPbrSet generate_knurl_textures(u32 w = 1024u, u32 h = 256u) {
    ProceduralPbrSet out{};
    out.base_color = {w, h, std::vector<u8>(static_cast<usize>(w) * h * 4u)};
    out.normal = {w, h, std::vector<u8>(static_cast<usize>(w) * h * 4u)};
    out.metallic_roughness = {w, h, std::vector<u8>(static_cast<usize>(w) * h * 4u)};

    // 16 sharp vertical CNC flutes x 8 fine horizontal micro-grooves per tile * (12x4 UV) = 192 vertical ribs x 32 rows (matches HTML 196x32!)
    constexpr f32 kFreqX = 16.0f;
    constexpr f32 kFreqY = 8.0f;
    for (u32 y = 0; y < h; ++y) {
        const f32 v = static_cast<f32>(y) / static_cast<f32>(h);
        for (u32 x = 0; x < w; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(w);
            const f32 gx = u * kFreqX * 2.0f * kPi;
            const f32 gy = v * kFreqY * 2.0f * kPi;
            const f32 vx = std::sin(gx) * 0.5f + 0.5f;   // strong crisp vertical fluting rib
            const f32 hy = std::cos(gy) * 0.5f + 0.5f;   // fine horizontal cross-cut
            // High-contrast CNC jewelry profile: razor-sharp vertical chrome ridges separated by deep black flutes
            const f32 rib = std::pow(vx, 1.35f) * (0.72f + 0.28f * std::pow(hy, 0.85f));
            const f32 occ = lerp(0.06f, 1.0f, rib);

            // Cool platinum-chrome peaks (0.98, 0.99, 1.00) & jet-black recessed grooves (0.025)
            const f32 cr = lerp(0.025f, 0.97f, rib) * occ;
            const f32 cg = lerp(0.025f, 0.98f, rib) * occ;
            const f32 cb = lerp(0.032f, 1.00f, rib) * occ;
            write_rgba(out.base_color.rgba, w, x, y, f_to_u8(cr), f_to_u8(cg), f_to_u8(cb), 255);

            // Crisp CNC machined facet tangent-space normal
            const f32 nx = -std::cos(gx) * 0.62f;
            const f32 ny =  std::sin(gy) * 0.24f;
            const Vec3 nrm = normalize(Vec3{nx, ny, 1.0f});
            write_rgba(out.normal.rgba, w, x, y, f_to_u8(nrm.x * 0.5f + 0.5f), f_to_u8(nrm.y * 0.5f + 0.5f), f_to_u8(nrm.z * 0.5f + 0.5f), 255);

            // Mirror-chrome ridges (rough 0.05) vs matte dark grooves (rough 0.55)
            const f32 rough = lerp(0.55f, 0.05f, rib);
            write_rgba(out.metallic_roughness.rgba, w, x, y, f_to_u8(occ), f_to_u8(rough), 255, 255);
        }
    }
    return out;
}

// Procedural Top-Cap Medallion PBR texture set (512x512: Matte Black-Plum Inset + Mirror Chrome Crown-M Logo)
inline ProceduralPbrSet generate_medallion_textures(u32 sz = 512u) {
    ProceduralPbrSet out{};
    out.base_color = {sz, sz, std::vector<u8>(static_cast<usize>(sz) * sz * 4u)};
    out.normal = {sz, sz, std::vector<u8>(static_cast<usize>(sz) * sz * 4u)};
    out.metallic_roughness = {sz, sz, std::vector<u8>(static_cast<usize>(sz) * sz * 4u)};

    for (u32 y = 0; y < sz; ++y) {
        const f32 v = (static_cast<f32>(y) / static_cast<f32>(sz - 1) - 0.5f) * 0.62f;
        for (u32 x = 0; x < sz; ++x) {
            const f32 u = (static_cast<f32>(x) / static_cast<f32>(sz - 1) - 0.5f) * 1.18f;
            const f32 ld = logo_sdf({u, v});
            const f32 mask = 1.0f - sst(-0.009f, 0.009f, ld);

            const f32 r = lerp(0.065f, 0.96f, mask);
            const f32 g = lerp(0.048f, 0.97f, mask);
            const f32 b = lerp(0.072f, 0.99f, mask);
            write_rgba(out.base_color.rgba, sz, x, y, f_to_u8(r), f_to_u8(g), f_to_u8(b), 255);

            // Engraved relief bevel normal along logo perimeter
            const f32 eps = 0.004f;
            const f32 gx = (logo_sdf({u + eps, v}) - logo_sdf({u - eps, v})) / (2.0f * eps);
            const f32 gy = (logo_sdf({u, v + eps}) - logo_sdf({u, v - eps})) / (2.0f * eps);
            const f32 edge = std::exp(-std::abs(ld) * 65.0f);
            const Vec3 nrm = normalize(Vec3{-gx * edge * 0.35f, -gy * edge * 0.35f, 1.0f});
            write_rgba(out.normal.rgba, sz, x, y, f_to_u8(nrm.x * 0.5f + 0.5f), f_to_u8(nrm.y * 0.5f + 0.5f), f_to_u8(nrm.z * 0.5f + 0.5f), 255);

            const f32 rough = lerp(0.38f, 0.04f, mask);
            const f32 metal = lerp(0.35f, 1.00f, mask);
            write_rgba(out.metallic_roughness.rgba, sz, x, y, 255, f_to_u8(rough), f_to_u8(metal), 255);
        }
    }
    return out;
}

// Procedural Vector-SDF "ROSE / De mai" Embossed Front Glass Label Texture (1024x1024 RGBA)
inline nova::renderer::ImageData generate_front_label_texture(u32 sz = 1024u) {
    nova::renderer::ImageData img{sz, sz, std::vector<u8>(static_cast<usize>(sz) * sz * 4u, 0)};

    auto sd_arc = [](Vec2 p, Vec2 c, f32 r, f32 a0, f32 a1) noexcept -> f32 {
        const Vec2 q{p.x - c.x, p.y - c.y};
        f32 a = std::atan2(q.y, q.x);
        // Normalize angle relative to a0..a1
        while (a < a0 - kPi) a += 2.0f * kPi;
        while (a > a1 + kPi) a -= 2.0f * kPi;
        const f32 ca = std::clamp(a, a0, a1);
        const Vec2 on{c.x + std::cos(ca) * r, c.y + std::sin(ca) * r};
        return std::hypot(p.x - on.x, p.y - on.y);
    };

    // Clean serif luxury wordmark SDF: "R O S E" + cursive-inspired "De mai"
    auto wordmark_sdf = [&](Vec2 p) noexcept -> f32 {
        f32 d = 1e6f;
        // ---- Top row: slender couture serif "R  O  S  E"
        constexpr f32 y0 = -0.005f, y1 = 0.165f, ym = 0.080f;
        constexpr f32 stroke = 0.0082f;
        constexpr f32 serif = 0.020f;

        // Letter 'R' at x in [-0.40, -0.27]
        {
            const f32 x = -0.37f;
            d = std::min(d, sd_seg_2d(p, {x, y0}, {x, y1}));
            d = std::min(d, sd_seg_2d(p, {x - serif, y0}, {x + serif, y0}));
            d = std::min(d, sd_seg_2d(p, {x - serif, y1}, {x + 0.055f, y1}));
            d = std::min(d, sd_arc(p, {x + 0.055f, 0.115f}, 0.040f, -kPi * 0.5f, kPi * 0.5f));
            d = std::min(d, sd_seg_2d(p, {x, ym}, {x + 0.055f, ym}));
            d = std::min(d, sd_seg_2d(p, {x + 0.042f, ym}, {x + 0.105f, y0}));
            d = std::min(d, sd_seg_2d(p, {x + 0.085f, y0}, {x + 0.122f, y0}));
        }
        // Letter 'O' at x = -0.105
        {
            const Vec2 q{(p.x + 0.105f) / 0.078f, (p.y - ym) / 0.080f};
            const f32 od = std::abs(std::hypot(q.x, q.y) - 1.0f) * 0.078f;
            d = std::min(d, od);
        }
        // Letter 'S' at x = +0.115
        {
            const f32 cx = 0.115f;
            d = std::min(d, sd_arc(p, {cx, 0.115f}, 0.042f, 0.25f, kPi * 1.48f));
            d = std::min(d, sd_arc(p, {cx, 0.035f}, 0.042f, -kPi * 0.92f, kPi * 0.48f));
        }
        // Letter 'E' at x = +0.295
        {
            const f32 x = 0.295f;
            d = std::min(d, sd_seg_2d(p, {x, y0}, {x, y1}));
            d = std::min(d, sd_seg_2d(p, {x - serif * 0.7f, y1}, {x + 0.095f, y1}));
            d = std::min(d, sd_seg_2d(p, {x, ym}, {x + 0.078f, ym}));
            d = std::min(d, sd_seg_2d(p, {x - serif * 0.7f, y0}, {x + 0.098f, y0}));
            d = std::min(d, sd_seg_2d(p, {x + 0.095f, y1}, {x + 0.095f, y1 - 0.022f}));
            d = std::min(d, sd_seg_2d(p, {x + 0.098f, y0}, {x + 0.098f, y0 + 0.024f}));
        }
        const f32 d_rose = d - stroke;

        // ---- Bottom row: elegant italic "De mai" (y centered at -0.13)
        f32 ds = 1e6f;
        constexpr f32 by = -0.175f;
        constexpr f32 bh = 0.068f;
        // Italic shear transform
        const Vec2 q{p.x - (p.y - by) * 0.22f, p.y};
        // 'D'
        ds = std::min(ds, sd_seg_2d(q, {-0.26f, by}, {-0.26f, by + bh * 1.45f}));
        ds = std::min(ds, sd_arc(q, {-0.24f, by + bh * 0.72f}, bh * 0.73f, -kPi * 0.5f, kPi * 0.5f));
        // 'e'
        ds = std::min(ds, sd_arc(q, {-0.12f, by + bh * 0.42f}, bh * 0.40f, -0.55f, kPi * 1.75f));
        ds = std::min(ds, sd_seg_2d(q, {-0.148f, by + bh * 0.44f}, {-0.092f, by + bh * 0.44f}));
        // 'm'
        ds = std::min(ds, sd_seg_2d(q, {-0.01f, by}, {-0.01f, by + bh * 0.80f}));
        ds = std::min(ds, sd_arc(q, {0.022f, by + bh * 0.52f}, 0.032f, 0.0f, kPi));
        ds = std::min(ds, sd_seg_2d(q, {0.054f, by}, {0.054f, by + bh * 0.52f}));
        ds = std::min(ds, sd_arc(q, {0.086f, by + bh * 0.52f}, 0.032f, 0.0f, kPi));
        ds = std::min(ds, sd_seg_2d(q, {0.118f, by}, {0.118f, by + bh * 0.52f}));
        // 'a'
        ds = std::min(ds, sd_arc(q, {0.185f, by + bh * 0.40f}, bh * 0.38f, 0.0f, 2.0f * kPi));
        ds = std::min(ds, sd_seg_2d(q, {0.212f, by}, {0.212f, by + bh * 0.76f}));
        // 'i' + dot
        ds = std::min(ds, sd_seg_2d(q, {0.262f, by}, {0.262f, by + bh * 0.76f}));
        ds = std::min(ds, std::hypot(q.x - 0.262f, q.y - (by + bh * 1.15f)) - 0.006f);

        const f32 d_sub = ds - 0.0052f;
        return std::min(d_rose, d_sub);
    };

    for (u32 y = 0; y < sz; ++y) {
        const f32 ny = 0.5f - static_cast<f32>(y) / static_cast<f32>(sz - 1);
        for (u32 x = 0; x < sz; ++x) {
            const f32 nx = static_cast<f32>(x) / static_cast<f32>(sz - 1) - 0.5f;
            const f32 d_silver = wordmark_sdf({nx, ny});
            const f32 d_shad = wordmark_sdf({nx - 0.0028f, ny + 0.0028f});
            const f32 a_silver = 1.0f - sst(-0.0018f, 0.0018f, d_silver);
            const f32 a_shad = (1.0f - sst(-0.0020f, 0.0020f, d_shad)) * (1.0f - a_silver * 0.90f);
            const f32 alpha = std::clamp(a_silver + a_shad * 0.72f, 0.0f, 1.0f);
            if (alpha > 0.01f) {
                // Luminous frosted platinum-silver engraving with delicate dark crystal shadow (matches Web video!)
                const f32 cr = lerp(0.06f, 0.88f, a_silver);
                const f32 cg = lerp(0.04f, 0.87f, a_silver);
                const f32 cb = lerp(0.07f, 0.93f, a_silver);
                write_rgba(img.rgba, sz, x, y, f_to_u8(cr), f_to_u8(cg), f_to_u8(cb), f_to_u8(alpha));
            }
        }
    }
    return img;
}

// Procedural Deep Dark Aubergine-Plum Velvet Studio Cyclorama Texture (matches HTML bgScene 1:1!)
inline nova::renderer::ImageData generate_velvet_backdrop_texture(LightPreset mode, u32 w = 512u, u32 h = 512u) {
    nova::renderer::ImageData img{w, h, std::vector<u8>(static_cast<usize>(w) * h * 4u)};
    for (u32 y = 0; y < h; ++y) {
        const f32 v = static_cast<f32>(y) / static_cast<f32>(h - 1);
        for (u32 x = 0; x < w; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(w - 1);
            Vec3 c{0.015f, 0.006f, 0.016f};
            if (mode == LightPreset::MotionGraphic) {
                c = (v > 0.48f) ? Vec3{0.62f, 0.80f, 0.58f} : Vec3{0.90f, 0.44f, 0.54f};
            } else if (mode == LightPreset::Sunlight) {
                c = Vec3{0.76f, 0.71f, 0.66f} * (0.94f + 0.06f * std::sin(u * 24.0f) * std::cos(v * 24.0f));
            } else {
                const bool soft = (mode == LightPreset::SoftStudio);
                const Vec3 dark_v = soft ? Vec3{0.022f, 0.009f, 0.024f} : Vec3{0.010f, 0.0038f, 0.011f};
                const Vec3 plum_v = soft ? Vec3{0.056f, 0.022f, 0.052f} : Vec3{0.030f, 0.011f, 0.028f};
                const f32 su = (u - 0.5f) * 2.0f;
                const f32 sv = (v - 0.5f) * 2.0f;
                const f32 beam = su * 0.82f + sv * 0.52f + 0.14f;
                const f32 main_b = std::exp(-(beam * beam) / (soft ? 0.28f : 0.14f));
                const f32 sec_f = std::exp(-((beam - 0.38f) * (beam - 0.38f)) / 0.050f) * 0.36f;
                const f32 vig = 1.0f - sst(0.25f, 1.30f, std::hypot(su * 0.75f, sv * 0.95f));
                c = lerp(dark_v, plum_v, std::clamp((main_b + sec_f) * (0.55f + 0.45f * vig), 0.0f, 1.0f));
            }
            auto lin2s = [](f32 lin) noexcept -> f32 { return std::pow(std::clamp(lin, 0.0f, 1.0f), 1.0f / 2.2f); };
            write_rgba(img.rgba, w, x, y, f_to_u8(lin2s(c.x)), f_to_u8(lin2s(c.y)), f_to_u8(lin2s(c.z)), 255);
        }
    }
    return img;
}

// Procedural Backlit Rose Diffuser Emissive Texture for Studio Cyclorama (makes RT glass & perfume glow!)
inline nova::renderer::ImageData generate_velvet_emissive_texture(LightPreset mode, u32 w = 512u, u32 h = 512u) {
    nova::renderer::ImageData img{w, h, std::vector<u8>(static_cast<usize>(w) * h * 4u, 0)};
    if (mode == LightPreset::Sunlight) return img;
    for (u32 y = 0; y < h; ++y) {
        const f32 v = static_cast<f32>(y) / static_cast<f32>(h - 1);
        for (u32 x = 0; x < w; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(w - 1);
            Vec3 e{0.0f, 0.0f, 0.0f};
            if (mode == LightPreset::MotionGraphic) {
                e = (v > 0.48f) ? Vec3{0.26f, 0.36f, 0.24f} : Vec3{0.42f, 0.16f, 0.22f};
            } else {
                const bool soft = (mode == LightPreset::SoftStudio);
                const f32 su = (u - 0.5f) * 2.0f;
                const f32 sv = (v - 0.5f) * 2.0f;
                // Luminous studio cyclorama glow behind the bottle + subtle diagonal velvet sheen
                const f32 beam = su * 0.82f + sv * 0.52f + 0.14f;
                const f32 sweep = std::exp(-(beam * beam) / (soft ? 0.32f : 0.18f));
                const f32 back_halo = std::exp(-std::hypot(su * 1.45f, (v - 0.52f) * 2.4f) * 2.0f);
                const f32 floor_glow = std::exp(-std::hypot(su * 1.6f, (v - 0.22f) * 3.2f) * 2.4f);
                e = Vec3{0.34f, 0.08f, 0.22f} * sweep * (soft ? 0.55f : 0.35f) +
                    Vec3{0.98f, 0.32f, 0.62f} * back_halo * (soft ? 0.95f : 0.82f) +
                    Vec3{0.46f, 0.14f, 0.30f} * floor_glow * 0.42f;
            }
            auto lin2s = [](f32 lin) noexcept -> f32 { return std::pow(std::clamp(lin, 0.0f, 1.0f), 1.0f / 2.2f); };
            write_rgba(img.rgba, w, x, y, f_to_u8(lin2s(e.x)), f_to_u8(lin2s(e.y)), f_to_u8(lin2s(e.z)), 255);
        }
    }
    return img;
}

// IEEE 754 float32 -> float16 converter for linear HDRI upload
inline nova::u16 f32_to_f16(f32 f) noexcept {
    if (!std::isfinite(f) || f <= 0.0f) return 0u;
    if (f > 65504.0f) f = 65504.0f;
    const u32 bits = std::bit_cast<u32>(f);
    const u32 sign = (bits >> 16u) & 0x8000u;
    const int exp = static_cast<int>((bits >> 23u) & 0xFFu) - 127 + 15;
    u32 mant = bits & 0x7FFFFFu;
    if (exp <= 0) {
        if (exp < -10) return static_cast<nova::u16>(sign);
        mant |= 0x800000u;
        const u32 shift = static_cast<u32>(14 - exp);
        return static_cast<nova::u16>(sign | (mant >> shift));
    }
    if (exp >= 31) return static_cast<nova::u16>(sign | 0x7BFFu);
    return static_cast<nova::u16>(sign | (static_cast<u32>(exp) << 10u) | (mant >> 13u));
}

// 1:1 Port of rose_de_mai_showcase.html env(dRaw) -> 2048x1024 Linear RGBA16F Studio Softbox HDRI Dome!
// Produces razor-sharp 10..12.5 HDR white softbox blades, 4.5 HDR rose backlight panel, & 0.0018 black negative fill!
inline nova::renderer::HdriImage generate_rose_studio_hdri(LightPreset mode, u32 w = 2048u, u32 h = 1024u) {
    nova::renderer::HdriImage out{};
    out.width = w;
    out.height = h;
    out.rgba16f.resize(static_cast<usize>(w) * h * 4u, 0u);
    out.info.width = w;
    out.info.height = h;
    out.info.format_label = "NOVA Rose Studio HDRI";

    auto bx = [](f32 ax, f32 ay, f32 hfx, f32 hfy, f32 s) noexcept -> f32 {
        ax = std::abs(ax);
        ay = std::abs(ay);
        return (1.0f - sst(hfx - s, hfx + s, ax)) * (1.0f - sst(hfy - s, hfy + s, ay));
    };

    const bool soft_mode = (mode == LightPreset::SoftStudio);
    const bool motion_mode = (mode == LightPreset::MotionGraphic);
    const nova::u16 one_f16 = f32_to_f16(1.0f);
    f64 sum_lum = 0.0;
    f32 peak_lum = 0.0f;

    for (u32 y = 0; y < h; ++y) {
        // Exact inverse of 01_common_sky.slang sample_hdri_env(): v = 0.5 - asin(d.y)/pi
        const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(h);
        const f32 theta = (0.5f - v) * kPi;
        const f32 ct = std::cos(theta);
        const f32 st = std::sin(theta);

        for (u32 x = 0; x < w; ++x) {
            // Exact inverse of sample_hdri_env(): u = atan2(d.z, d.x)/(2*pi) + 0.5
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(w);
            const f32 phi = (u - 0.5f) * 2.0f * kPi;
            const Vec3 d{ct * std::cos(phi), st, ct * std::sin(phi)};

            Vec3 c{0.0f, 0.0f, 0.0f};
            if (motion_mode) {
                c = Vec3{0.02f, 0.02f, 0.02f}
                    + Vec3{5.0f, 5.0f, 5.0f} * sst(0.90f, 1.0f, d.y)
                    + Vec3{3.0f, 3.0f, 3.0f} * sst(0.90f, 1.0f, d.x);
            } else {
                // Deep black negative fill base (gives jewel-like contrast on crystal shoulders & chrome cap!)
                c = soft_mode ? Vec3{0.012f, 0.005f, 0.012f} : Vec3{0.0018f, 0.0008f, 0.0020f};
                const Vec3 up_grad = soft_mode ? Vec3{0.025f, 0.010f, 0.022f} : Vec3{0.006f, 0.002f, 0.006f};
                c = c + up_grad * sst(-0.20f, 1.0f, d.y);

                // 1. Top Strip Softbox (10.0-11.0 HDR) + Soft Studio Top Fill
                if (d.y > 0.05f) {
                    const f32 uvx = d.x / d.y;
                    const f32 uvz = d.z / d.y;
                    const f32 strip = bx(uvx + 0.36f, uvz - 0.22f, 0.55f, 0.11f, 0.08f);
                    const f32 top_fill = soft_mode ? bx(uvx - 0.05f, uvz - 0.15f, 0.95f, 0.35f, 0.20f) * 2.2f : 0.0f;
                    c = c + Vec3{10.0f, 10.2f, 11.0f} * strip + Vec3{1.5f, 1.3f, 1.4f} * top_fill;
                }
                // 2. Right Key Box (12.0-12.5 HDR) + Right Rim Blade (8.5-9.5 HDR)
                if (d.x > 0.05f) {
                    const f32 uvx = (d.z - 0.28f) / d.x;
                    const f32 uvy = (d.y + 0.05f) / d.x;
                    const f32 key_box = bx(uvx, uvy, 0.28f, 1.45f, 0.07f);
                    const f32 rim_blade = bx(uvx + 0.68f, uvy, 0.05f, 1.50f, 0.025f);
                    c = c + Vec3{12.0f, 11.5f, 12.5f} * key_box + Vec3{8.5f, 8.5f, 9.5f} * rim_blade;
                }
                // 3. Left Edge Blade (8.0-9.0 HDR) + Soft Studio Left Fill
                if (d.x < -0.05f) {
                    const f32 inv = -1.0f / d.x;
                    const f32 uvx = (d.z + 0.12f) * inv;
                    const f32 uvy = d.y * inv;
                    const f32 edge_blade = bx(uvx - 0.72f, uvy, 0.022f, 1.45f, 0.015f);
                    const f32 left_fill = soft_mode ? bx(uvx, uvy, 0.25f, 1.30f, 0.10f) * 2.4f : 0.0f;
                    c = c + Vec3{8.0f, 8.2f, 9.0f} * edge_blade + Vec3{1.2f, 1.0f, 1.2f} * left_fill;
                }
                // 4. Back Rose Glow Panel (4.5-5.5 HDR) + Back Top Rim Strip (5.0-5.5 HDR)
                if (d.z < -0.05f) {
                    const f32 inv = -1.0f / d.z;
                    const f32 uvx = (d.x - 0.05f) * inv;
                    const f32 uvy = (d.y + 0.06f) * inv;
                    const Vec3 rose_glow = soft_mode ? Vec3{5.5f, 1.8f, 3.5f} : Vec3{4.5f, 1.2f, 2.5f};
                    c = c + rose_glow * bx(uvx, uvy, 0.95f, 0.72f, 0.28f);
                    c = c + Vec3{5.0f, 4.5f, 5.5f} * bx(uvx, uvy - 0.42f, 2.20f, 0.035f, 0.02f);
                }
            }

            const f32 lum = c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
            sum_lum += static_cast<f64>(lum);
            if (lum > peak_lum) peak_lum = lum;

            const usize oi = (static_cast<usize>(y) * w + x) * 4u;
            out.rgba16f[oi + 0u] = f32_to_f16(c.x);
            out.rgba16f[oi + 1u] = f32_to_f16(c.y);
            out.rgba16f[oi + 2u] = f32_to_f16(c.z);
            out.rgba16f[oi + 3u] = one_f16;
        }
    }

    out.info.dominant_dir = normalize(Vec3{0.82f, 0.35f, 0.25f});
    out.info.dominant_color = {1.0f, 0.96f, 1.0f};
    out.info.peak_luminance = peak_lum;
    out.info.avg_luminance = static_cast<f32>(sum_lum / static_cast<f64>(static_cast<usize>(w) * h));
    out.info.sky_up_luminance = out.info.avg_luminance;
    return out;
}

// ---- Synthesized 48 kHz Studio Audio Clips (Cap Pop + Perfume Spritz) ----
inline std::shared_ptr<const nova::audio::AudioClip> make_cap_sound_clip(bool opening) {
    auto clip = std::make_shared<nova::audio::AudioClip>();
    clip->sample_rate = 48000u;
    clip->channels = 1u;
    const usize n = 6720u; // 0.14s
    clip->mono_samples.resize(n);
    const f32 f0 = opening ? 480.0f : 310.0f;
    const f32 f1 = opening ? 140.0f : 110.0f;
    const f32 peak = opening ? 0.42f : 0.48f;
    f32 phase = 0.0f;
    for (usize i = 0; i < n; ++i) {
        const f32 t = static_cast<f32>(i) / 48000.0f;
        const f32 k = std::clamp(t / 0.08f, 0.0f, 1.0f);
        const f32 freq = f0 * std::pow(f1 / f0, k);
        phase += 2.0f * kPi * freq / 48000.0f;
        const f32 env = (t < 0.005f) ? (t / 0.005f) : std::exp(-(t - 0.005f) * 32.0f);
        clip->mono_samples[i] = std::sin(phase) * peak * env;
    }
    return clip;
}

inline std::shared_ptr<const nova::audio::AudioClip> make_spritz_sound_clip() {
    auto clip = std::make_shared<nova::audio::AudioClip>();
    clip->sample_rate = 48000u;
    clip->channels = 1u;
    const usize n = 16320u; // 0.34s
    clip->mono_samples.resize(n);
    u32 rng = 0xA704123u;
    // Simple 2-pole bandpass around 4.2 kHz (fs = 48 kHz)
    f32 y1 = 0.0f, y2 = 0.0f, x1 = 0.0f, x2 = 0.0f;
    const f32 w0 = 2.0f * kPi * 4200.0f / 48000.0f;
    const f32 alpha = std::sin(w0) / (2.0f * 0.75f);
    const f32 b0 = alpha, b2 = -alpha;
    const f32 a0 = 1.0f + alpha, a1 = -2.0f * std::cos(w0), a2 = 1.0f - alpha;
    for (usize i = 0; i < n; ++i) {
        rng = rng * 1664525u + 1013904223u;
        const f32 raw = (static_cast<f32>((rng >> 8u) & 0xFFFFFFu) / static_cast<f32>(0xFFFFFFu)) * 2.0f - 1.0f;
        const f32 u = static_cast<f32>(i) / static_cast<f32>(n);
        const f32 env = std::sin(std::min(1.0f, u * 12.0f) * kPi * 0.5f) * std::pow(1.0f - u, 1.8f);
        const f32 x0 = raw * env;
        const f32 y0 = (b0 * x0 + b2 * x2 - a1 * y1 - a2 * y2) / a0;
        x2 = x1; x1 = x0; y2 = y1; y1 = y0;
        clip->mono_samples[i] = std::clamp(y0 * 0.65f, -0.95f, 0.95f);
    }
    return clip;
}

} // namespace guerrilla::rose
